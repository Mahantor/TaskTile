// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "ui/SettingsWindow.h"

#include <commdlg.h>
#include <wincodec.h>
#include <shellapi.h>

#include "common/Util.h"
#include "platform/TaskbarPin.h"
#include "platform/Theme.h"
#include "ui/Menus.h"
#include "ui/Pager.h"

#include <d2d1helper.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace tt {

const wchar_t* SettingsWindow::kPageNames[9] = {
    L"General",     L"Launcher", L"Appearance",   L"Animation", L"Position",
    L"Performance", L"Applications", L"Screens", L"About"};

const wchar_t* SettingsWindow::kPageSubtitles[9] = {
    L"Startup behaviour and where TaskTile keeps your data",
    L"How the menu opens, closes and how large it is",
    L"Colour, glow and shape of the tile and the menu",
    L"Motion used when the menu appears",
    L"Where the tile sits on screen",
    L"Icon caching and resource use",
    L"Add, remove, reorder or send entries to another screen",
    L"Independent screens above the pager, and how they look",
    L"Version, storage locations and live resource usage"};

const Glyph SettingsWindow::kPageGlyphs[9] = {
    Glyph::Tune, Glyph::Panel, Glyph::Droplet, Glyph::Curve, Glyph::Move,
    Glyph::Bolt, Glyph::Tiles, Glyph::Grid,    Glyph::Info};

namespace {

constexpr wchar_t kSettingsClass[] = L"TaskTile.Settings";

// Layout, in logical pixels at 96 DPI.
constexpr int kWidth = 900;
constexpr int kHeight = 780;
constexpr int kNavWidth = 212;

// Posted by a control's setter when the page structure changes: the work happens after the click
// handler has returned, so the control that fired is no longer in use.
constexpr UINT kCommitLater = WM_APP + 21;   // apply settings after the click handler returns
constexpr UINT kRebuildLater = WM_APP + 22;  // rebuild the page once the click is over
constexpr int kNavItemHeight = 44;
constexpr int kNavTop = 118;
constexpr int kContentLeft = 244;
constexpr int kContentRight = 868;
constexpr int kHeaderTitleTop = 24;
constexpr int kFirstRowTop = 104;
constexpr int kRowHeightHint = 70;
constexpr int kRowHeightCompact = 56;
constexpr int kRowGap = 10;
constexpr int kSectionHeight = 30;

std::wstring FormatPercent(double fraction) {
  wchar_t buffer[16];
  std::swprintf(buffer, 16, L"%d%%", static_cast<int>(std::lround(fraction * 100.0)));
  return buffer;
}

std::wstring FormatNumber(int value) { return std::to_wstring(value); }

}  // namespace

SettingsWindow::~SettingsWindow() { Destroy(); }

bool SettingsWindow::Create(HINSTANCE instance) {
  instance_ = instance;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  wc.lpszClassName = kSettingsClass;
  if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

  // Size the outer window so the client area is exactly the design size at 96 DPI.
  constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  RECT frame{0, 0, kWidth, kHeight};
  AdjustWindowRectEx(&frame, kStyle, FALSE, 0);
  hwnd_ = CreateWindowExW(0, kSettingsClass, L"TaskTile settings", kStyle, CW_USEDEFAULT,
                          CW_USEDEFAULT, frame.right - frame.left, frame.bottom - frame.top,
                          nullptr, nullptr, instance, this);
  if (hwnd_ == nullptr) return false;

  const HICON icon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  if (icon != nullptr) {
    SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
    SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
  }
  ApplyThemeToWindow();
  return true;
}

void SettingsWindow::Destroy() {
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, statsTimer_);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  canvas_.Reset();
}

void SettingsWindow::ApplyThemeToWindow() {
  if (hwnd_ == nullptr) return;
  const BOOL dark = Theme::Instance().Dark() ? TRUE : FALSE;
  DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
  const int corner = 2;  // DWMWCP_ROUND
  DwmSetWindowAttribute(hwnd_, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
}

bool SettingsWindow::IsVisible() const {
  return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE;
}

void SettingsWindow::ReloadApps() {
  BuildPage(page_);
  Layout();
  Repaint();
}

IDWriteTextFormat* SettingsWindow::TextFormat(float pixels, int weight, int align) const {
  // One place where the settings window's own type is derived: a user scale over the design size and
  // a user weight offset over the design weight. Everything drawn in this window comes through here.
  const float scale = static_cast<float>(dpi_) / 96.0f;
  const int shifted = std::clamp(textWeight_ + (weight - 500), 100, 950);
  return Gfx::Format(pixels * scale * textScale_, shifted, align);
}

// Row labels wrap instead of being cut: at a larger user scale a long label takes a second line.
IDWriteTextFormat* SettingsWindow::LabelFormat(float pixels, int weight) const {
  const float scale = static_cast<float>(dpi_) / 96.0f;
  const int shifted = std::clamp(textWeight_ + (weight - 500), 100, 950);
  return Gfx::FormatWrapped(pixels * scale * textScale_, shifted, 0);
}

void SettingsWindow::SetTypography(double textScale, int textWeight) {
  textScale_ = static_cast<float>(std::clamp(textScale, 0.85, 1.45));
  textWeight_ = std::clamp(textWeight, 300, 700);
  Layout();
  Repaint();
}

void SettingsWindow::Show(const Settings& settings) {
  if (hwnd_ == nullptr) return;
  draft_ = settings;
  page_ = 0;
  dpi_ = DpiForWindowSafe(hwnd_);

  // A larger text needs a wider window, otherwise every label wraps and the page turns into a
  // column of two-line rows.
  const float textK = std::max(1.0f, static_cast<float>(settings.uiTextScale));
  const int widened = static_cast<int>(std::lround(kWidth * (1.0 + (textK - 1.0) * 0.45)));
  const int clientW = Scale(widened, dpi_);
  const int clientH = Scale(kHeight, dpi_);
  const int screenW = GetSystemMetrics(SM_CXSCREEN);
  const int screenH = GetSystemMetrics(SM_CYSCREEN);
  // Account for the frame so the client area matches the design size at this DPI.
  RECT frame{0, 0, clientW, clientH};
  AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE)), dpi_);
  const int outerW = frame.right - frame.left;
  const int outerH = frame.bottom - frame.top;
  // Never exceed the work area: on a high-DPI screen the designed window can be taller than
  // the display, and the content area scrolls instead of running off-screen.
  MONITORINFO monitorInfo{};
  monitorInfo.cbSize = sizeof(monitorInfo);
  GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY), &monitorInfo);
  const int availableW = monitorInfo.rcWork.right - monitorInfo.rcWork.left - 32;
  const int availableH = monitorInfo.rcWork.bottom - monitorInfo.rcWork.top - 48;
  const int width = std::min(outerW, availableW);
  const int height = std::min(outerH, availableH);
  const int x = std::max(20, (screenW - width) / 2);
  const int y = std::max(20, (screenH - height) / 2 - 24);
  // A minimized window ignores SW_SHOW: it comes back still minimized, which read as "the settings
  // window does not return". Restore it first (that also brings it forward), then place it.
  const bool wasMinimized = IsIconic(hwnd_) != FALSE;
  if (wasMinimized) ShowWindow(hwnd_, SW_RESTORE);
  SetWindowPos(hwnd_, HWND_TOP, x, y, width, height, SWP_NOOWNERZORDER);

  ApplyThemeToWindow();
  BuildPage(page_);
  Layout();
  if (!wasMinimized) ShowWindow(hwnd_, SW_SHOW);
  DragAcceptFiles(hwnd_, TRUE);  // dropping files here adds them to the shutter
  SetForegroundWindow(hwnd_);
  SetTimer(hwnd_, statsTimer_, 1000, nullptr);
  Repaint();

}

void SettingsWindow::Hide() {
  if (hwnd_ == nullptr) return;
  KillTimer(hwnd_, statsTimer_);
  ShowWindow(hwnd_, SW_HIDE);
  if (callbacks_.onClosed) callbacks_.onClosed();
}

void SettingsWindow::SyncFromSettings(const Settings& settings) {
  if (!IsVisible()) return;
  draft_ = settings;
  BuildPage(page_);
  Layout();
  ApplyThemeToWindow();
  Repaint();
}

void SettingsWindow::SetPage(int page) {
  if (page < 0 || page >= 9 || page == page_) return;
  page_ = page;
  hoverIndex_ = -1;
  scroll_ = 0;
  BuildPage(page_);
  Layout();
  Repaint();
}

namespace {

std::wstring HexOf(unsigned rgb) {
  wchar_t buffer[8]{};
  swprintf_s(buffer, L"#%02X%02X%02X", (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
  return buffer;
}

// A colour wheel sampled into a grid: 12 hues x 4 shades, plus neutrals. Every entry is a real
// choice, so the flyout below works as a colour picker, not just a list of six presets.
void BuildPalette(std::vector<std::wstring>& labels, std::vector<std::wstring>& colors) {
  static const float kShades[] = {0.95f, 0.80f, 0.62f, 0.45f};
  for (float shade : kShades) {
    for (int hue = 0; hue < 12; ++hue) {
      const float h = static_cast<float>(hue) / 12.0f;
      const float s = 0.72f;
      const float v = shade;
      // HSV -> RGB
      const float c = v * s;
      const float x = c * (1.0f - std::fabs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
      const float m = v - c;
      float r = 0, g = 0, b = 0;
      const int sector = static_cast<int>(h * 6.0f);
      switch (sector) {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
      }
      const unsigned rgb = (static_cast<unsigned>(std::lround((r + m) * 255.0f)) << 16) |
                           (static_cast<unsigned>(std::lround((g + m) * 255.0f)) << 8) |
                           static_cast<unsigned>(std::lround((b + m) * 255.0f));
      labels.push_back(HexOf(rgb));
      colors.push_back(HexOf(rgb));
    }
  }
  static const unsigned kNeutrals[] = {0x000000, 0x1C2027, 0x2A2F38, 0x3A3F49,
                                       0x4C525C, 0x5F6670, 0x767D88, 0x9AA0AC,
                                       0xB6BCC6, 0xC9CED8, 0xE2E6EC, 0xF7F8FB};
  for (unsigned rgb : kNeutrals) {
    labels.push_back(HexOf(rgb));
    colors.push_back(HexOf(rgb));
  }
}

unsigned ColorFromHex(const std::wstring& hex) {
  if (hex.size() < 7 || hex[0] != L'#') return 0;
  return static_cast<unsigned>(wcstoul(hex.c_str() + 1, nullptr, 16)) & 0xFFFFFF;
}

float HueFromRgb(unsigned rgb) {
  const float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
  const float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
  const float b = static_cast<float>(rgb & 0xFF) / 255.0f;
  const float maxValue = std::max({r, g, b});
  const float minValue = std::min({r, g, b});
  const float delta = maxValue - minValue;
  if (delta <= 0.0001f) return 0.0f;
  float hue = 0.0f;
  if (maxValue == r) {
    hue = std::fmod((g - b) / delta, 6.0f);
  } else if (maxValue == g) {
    hue = (b - r) / delta + 2.0f;
  } else {
    hue = (r - g) / delta + 4.0f;
  }
  hue /= 6.0f;
  return hue < 0.0f ? hue + 1.0f : hue;
}

unsigned ColorFromHsv(float hue, float saturation, float value) {
  const float h = hue - std::floor(hue);
  const float c = value * saturation;
  const float x = c * (1.0f - std::fabs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
  const float m = value - c;
  float r = 0, g = 0, b = 0;
  const int sector = static_cast<int>(h * 6.0f);
  switch (sector) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
  }
  return ((static_cast<unsigned>(std::lround((r + m) * 255.0f)) & 0xFF) << 16) |
         ((static_cast<unsigned>(std::lround((g + m) * 255.0f)) & 0xFF) << 8) |
         (static_cast<unsigned>(std::lround((b + m) * 255.0f)) & 0xFF);
}

// The one palette geometry, used by the dropdown and by the inline row: a 12 x N grid of chips, a row
// of neutrals, and a continuous hue strip down the right side. Sharing it is what makes every colour
// picker in the app look and behave the same.
struct PaletteLayout {
  RECT box{};                  // the whole panel
  std::vector<RECT> cells;     // one per option, in option order
  RECT strip{};                // the hue spectrum
  int columns = 12;
};

// Marks the chip under the pointer with a thin ring - no glyph on the colour itself, so the swatch
// stays a pure colour sample. The hand cursor is what says "click me".
void PaintChipHover(ID2D1RenderTarget* rt, const D2D1_RECT_F& chip, const ColorF& accent, float s,
                    bool darkSurface) {
  (void)darkSurface;
  StrokeRoundRect(rt, D2D1::RectF(chip.left - 1.5f * s, chip.top - 1.5f * s,
                                  chip.right + 1.5f * s, chip.bottom + 1.5f * s),
                  5.0f * s, SetAlpha(accent, 1.0f), 1.8f * s);
}

PaletteLayout BuildPaletteLayout(int optionCount, int left, int top, int right, float scale,
                                 int dpiScale) {
  // The palette scales with the window's text too, so the hex labels inside stay readable.
  // The chips follow the text, but only up to a point: past ~38px a colour sample stops reading as
  // a swatch and starts eating the panel. The gaps and the strip keep their proportions.
  const float k = std::max(1.0f, scale);
  auto sled = [dpiScale](int dip, float factor, int lo, int hi) {
    const int value = static_cast<int>(std::lround(MulDiv(dip, dpiScale, 96) * factor));
    return std::clamp(value, MulDiv(lo, dpiScale, 96), MulDiv(hi, dpiScale, 96));
  };
  // A compact palette: the chips are samples, not buttons, so they stay small and the whole panel
  // still grows and shrinks with the text size the user picked.
  const int cell = sled(23, k, 20, 30);
  const int gap = sled(5, k, 5, 7);
  const int pad = sled(11, k, 10, 15);
  const int stripW = sled(19, k, 18, 24);
  const int stripGap = sled(9, k, 8, 12);
  // Twelve neutrals, not six: the bottom row then fills the same twelve columns as the hue grid
  // instead of leaving half of it empty.
  const int neutrals = std::min(12, optionCount);
  const int hues = std::max(0, optionCount - neutrals);
  PaletteLayout layout;
  // Columns come from the room available, not a fixed twelve: at a large text size a fixed grid
  // ran past the right edge and the last chips were clipped.
  const int available = right - left - pad * 2 - stripGap - stripW;
  layout.columns = std::clamp((available + gap) / (cell + gap), 4, 12);
  const int rows = std::max(1, (hues + layout.columns - 1) / layout.columns);
  const int gridW = layout.columns * cell + (layout.columns - 1) * gap;
  const int gridH = rows * (cell + gap) - gap;
  const int width = pad * 2 + gridW + stripGap + stripW;
  const int height = pad * 2 + gridH + MulDiv(10, dpiScale, 96) + cell;
  layout.box = RECT{right - width, top, right, top + height};
  const int x0 = layout.box.left + pad;
  const int y0 = layout.box.top + pad;
  for (int i = 0; i < hues; ++i) {
    const int x = x0 + (i % layout.columns) * (cell + gap);
    const int y = y0 + (i / layout.columns) * (cell + gap);
    layout.cells.push_back(RECT{x, y, x + cell, y + cell});
  }
  const int neutralY = y0 + gridH + MulDiv(10, dpiScale, 96);
  for (int i = 0; i < neutrals; ++i) {
    const int x = x0 + i * (cell + gap);
    layout.cells.push_back(RECT{x, neutralY, x + cell, neutralY + cell});
  }
  layout.strip = RECT{x0 + gridW + stripGap, y0, x0 + gridW + stripGap + stripW, neutralY + cell};
  return layout;
}

}  // namespace

void SettingsWindow::BuildPage(int page) {
  // A rebuild of the same page (a setting changed) keeps the pill's slide alive; only a page
  // change drops it. The control order on a page is stable, so the index still points at it.
  if (page != page_) segAnimIndex_ = -1;
  if (page == page_ && segAnimIndex_ >= static_cast<int>(controls_.size())) segAnimIndex_ = -1;
  controls_.clear();
  page_ = page;
  // The flyout indexes into controls_: a rebuilt page must forget it, or it paints from a control
  // that no longer exists (an out-of-range read, and a blank window).
  openPicker_ = -1;
  pickerItems_.clear();
  pickerScroll_ = 0;
  pickerHover_ = -1;

  auto section = [&](const wchar_t* label) {
    Control c;
    c.kind = Kind::Section;
    c.label = label;
    controls_.push_back(std::move(c));
  };
  auto toggle = [&](const wchar_t* label, const wchar_t* hint, bool value,
                    std::function<void(double)> setter) {
    Control c;
    c.kind = Kind::Toggle;
    c.label = label;
    c.hint = hint ? hint : L"";
    c.value = value ? 1.0 : 0.0;
    c.onSet = std::move(setter);
    controls_.push_back(std::move(c));
  };
  // Rows that used to be "- value +" are sliders now; `step` keeps them snapping to the same values.
  auto stepper = [&](const wchar_t* label, const wchar_t* hint, double value, double minValue,
                     double maxValue, double step, std::function<void(double)> setter) {
    Control c;
    c.kind = Kind::Slider;
    c.label = label;
    c.hint = hint ? hint : L"";
    c.value = value;
    c.minValue = minValue;
    c.maxValue = maxValue;
    c.step = step;
    c.onSet = std::move(setter);
    controls_.push_back(std::move(c));
  };
  auto cycle = [&](const wchar_t* label, const wchar_t* hint, std::vector<std::wstring> options,
                   int index, std::function<void(double)> setter) {
    Control c;
    c.kind = Kind::Cycle;
    c.label = label;
    c.hint = hint ? hint : L"";
    c.options = std::move(options);
    c.value = index;
    c.maxValue = static_cast<double>(c.options.size() - 1);
    c.onSet = std::move(setter);
    controls_.push_back(std::move(c));
  };
  // An inline palette: the same grid the colour picker shows, but laid out under its row.
  auto paletteRow = [&](const wchar_t* label, bool shown, unsigned current,
                        std::function<void(unsigned)> setter) {
    Control c;
    c.kind = Kind::Palette;
    c.label = label;
    c.hint = L"";
    if (shown) BuildPalette(c.options, c.optionGlyphs);   // empty means: takes no room at all
    c.value = 0;
    for (size_t i = 0; i < c.optionGlyphs.size(); ++i) {
      if (ColorFromHex(c.optionGlyphs[i]) == (current & 0xFFFFFF)) c.value = static_cast<double>(i);
    }
    c.maxValue = static_cast<double>(std::max<size_t>(1, c.optionGlyphs.size()) - 1);
    c.onSet = [colors = c.optionGlyphs, setter](double v) {
      const int i = static_cast<int>(std::lround(v));
      if (i < 0 || i >= static_cast<int>(colors.size())) return;
      setter(ColorFromHex(colors[static_cast<size_t>(i)]));
    };
    c.onColorPicked = setter;
    c.colourValue = current & 0xFFFFFF;   // free colours outside the grid still open the wheel right
    controls_.push_back(std::move(c));
  };
  // A picker: the row shows the current value; clicking it drops a flyout with every option, so a
  // long list (every installed font) is browsed in place instead of cycled one at a time.
  auto picker = [&](const wchar_t* label, const wchar_t* hint, std::vector<std::wstring> options,
                    std::vector<std::wstring> glyphs, int index,
                    std::function<void(double)> setter) {
    Control c;
    c.kind = Kind::Picker;
    c.label = label;
    c.hint = hint ? hint : L"";
    c.options = std::move(options);
    c.optionGlyphs = std::move(glyphs);
    c.value = index;
    c.maxValue = static_cast<double>(std::max<size_t>(1, c.options.size()) - 1);
    c.onSet = std::move(setter);
    controls_.push_back(std::move(c));
  };
  // A segmented picker: every option is on screen and one click chooses it.
  auto segment = [&](const wchar_t* label, const wchar_t* hint, std::vector<std::wstring> options,
                     int index, std::function<void(double)> setter) {
    Control c;
    c.kind = Kind::Segment;
    c.label = label;
    c.hint = hint ? hint : L"";
    c.options = std::move(options);
    c.value = index;
    c.maxValue = static_cast<double>(c.options.size() - 1);
    c.onSet = std::move(setter);
    controls_.push_back(std::move(c));
  };
  // Fonts are chosen from a short, curated set that belongs to the design - not from the Windows
  // font dialog, which would offer hundreds of faces that break the interface.
  auto fontRow = [&](const wchar_t* label, const wchar_t* hint, const std::wstring& current,
                     bool allowFollow, std::function<void(const std::wstring&)> setter) {
    struct Face {
      const wchar_t* label;
      const wchar_t* family;
    };
    static const Face kFaces[] = {{L"Segoe UI Variable", L"Segoe UI Variable"},
                                  {L"Segoe UI", L"Segoe UI"},
                                  {L"Inter", L"Inter"},
                                  {L"Bahnschrift", L"Bahnschrift"}};
    std::vector<std::wstring> labels;
    std::vector<std::wstring> families;
    std::wstring selected = current;
    if (selected.empty() || !Gfx::HasFamily(selected)) selected = Gfx::InterfaceFont();
    int index = 0;
    if (allowFollow) {
      labels.push_back(L"Same as interface");
      families.push_back(Gfx::InterfaceFont());
      if (selected == Gfx::InterfaceFont()) index = 0;
    }
    for (const Face& face : kFaces) {
      const std::wstring family = face.family;
      if (!Gfx::HasFamily(family)) continue;
      labels.push_back(face.label);
      families.push_back(family);
      if (family == selected) index = static_cast<int>(families.size()) - 1;
    }
    // Every installed family joins the list (the added font files are registered, so they are in it).
    for (const std::wstring& family : Gfx::InstalledFamilies()) {
      bool known = false;
      for (const std::wstring& existing : families) {
        if (existing == family) known = true;
      }
      if (!known) {
        labels.push_back(family);
        families.push_back(family);
        if (family == selected) index = static_cast<int>(families.size()) - 1;
      }
    }
    if (index == 0 && !allowFollow && families.size() > 1) index = 1;
    const int rowId = ++fontRowSeq_;
    picker(label, hint, labels, families, index, [this, families, setter, rowId](double v) {
      const int i = static_cast<int>(std::lround(v));
      if (i < 0 || i >= static_cast<int>(families.size())) return;
      const std::wstring chosen = families[static_cast<size_t>(i)];
      setter(chosen);
      Commit();
      // Picking another family must also clear the card list under this row, or the added font
      // keeps its selected outline after the dropdown moved away from it.
      for (Control& control : controls_) {
        if (control.kind != Kind::FontList || control.groupId != rowId) continue;
        control.value = -1;
        for (size_t card = 0; card < control.options.size(); ++card) {
          if (control.options[card] == chosen) control.value = static_cast<double>(card);
        }
      }
      Repaint();
    });
    controls_.back().hasAddButton = true;   // the + button that opens Explorer for a font file
    controls_.back().groupId = rowId;

    // The added font files, one card each: click a card to apply it, press its minus to delete it.
    std::vector<std::pair<std::wstring, std::wstring>> added;
    if (callbacks_.onListFonts) added = callbacks_.onListFonts();
    if (!added.empty()) {
      Control list;
      list.kind = Kind::FontList;
      list.label = L"Added fonts";
      list.hint = L"Click one to use it; the minus deletes the file";
      for (const auto& entry : added) list.options.push_back(entry.first);
      list.value = -1;
      for (size_t i = 0; i < list.options.size(); ++i) {
        if (list.options[i] == selected) list.value = static_cast<double>(i);
      }
      list.groupId = rowId;
      list.onSet = [this, added, setter](double v) {
        const int i = static_cast<int>(std::lround(v));
        if (i < 0 || i >= static_cast<int>(added.size())) return;
        setter(added[static_cast<size_t>(i)].first);
        Commit();
        BuildPage(page_);
        Layout();
        Repaint();
      };
      controls_.push_back(std::move(list));
    }
  };

  auto slider = [&](const wchar_t* label, const wchar_t* hint, double value, double minValue,
                    double maxValue, std::function<void(double)> setter) {
    Control c;
    c.kind = Kind::Slider;
    c.label = label;
    c.hint = hint ? hint : L"";
    c.value = value;
    c.minValue = minValue;
    c.maxValue = maxValue;
    c.onSet = std::move(setter);
    controls_.push_back(std::move(c));
  };
  auto button = [&](Glyph glyph, const wchar_t* label, std::function<void()> action) {
    Control c;
    c.kind = Kind::Button;
    c.glyph = glyph;
    c.label = label;
    c.onPress = std::move(action);
    controls_.push_back(std::move(c));
  };
  auto info = [&](const std::wstring& text) {
    Control c;
    c.kind = Kind::Info;
    c.label = text;
    controls_.push_back(std::move(c));
  };

  switch (page) {
    case 0:  // General
      section(L"Startup");
      toggle(L"Start with Windows", L"Launch TaskTile automatically when you sign in",
             draft_.startWithWindows,
             [this](double v) { draft_.startWithWindows = v > 0.5; });
      toggle(L"Start minimized", L"Run in the tray without opening the shutter at login",
             draft_.startMinimized, [this](double v) { draft_.startMinimized = v > 0.5; });
      toggle(L"Single instance", L"Keep only one copy of TaskTile running", draft_.singleInstance,
             [this](double v) { draft_.singleInstance = v > 0.5; });
      toggle(L"Keyboard shortcut", L"Ctrl+Alt+Space opens the launcher without a taskbar icon",
             draft_.hotkeyEnabled, [this](double v) { draft_.hotkeyEnabled = v > 0.5; });
      section(L"Taskbar");
      toggle(L"Taskbar button", L"Keep a TaskTile button on the taskbar while it runs",
             draft_.showTaskbarButton, [this](double v) { draft_.showTaskbarButton = v > 0.5; });
      // The floating tile is gone: the taskbar button and the shutter are the whole product.
      {
      const bool pinnedNow = TaskbarPin::IsPinnedToTaskbar();
      button(Glyph::Grid, pinnedNow ? L"Pinned to taskbar" : L"Pin to taskbar...", [this] {
        std::wstring detail;
        if (callbacks_.onPin && callbacks_.onPin(&detail)) {
          dialogs::ShowInfo(hwnd_, L"Pin to taskbar",
                            L"TaskTile is pinned. Clicking that icon toggles the launcher, and it "
                            L"stays there while TaskTile is closed.");
          BuildPage(page_);
          Layout();
          Repaint();
          return;
        }
        // Windows refused: put the shortcut in front of the user instead of a wall of instructions.
        // Explorer opens with TaskTile.lnk selected, so "Pin to taskbar" in its context menu (or the
        // Start menu entry) is literally the next click.
        std::wstring error;
        if (!TaskbarPin::RevealShortcut(&error)) {
          dialogs::ShowError(hwnd_, L"TaskTile", error + L"\n\n(" + detail + L")");
          return;
        }
        dialogs::ShowInfo(hwnd_, L"Pin to taskbar",
                          L"Windows refused the automatic pin (" + detail + L"), so the Start menu "
                          L"folder is open with TaskTile selected: right-click it and choose "
                          L"\"Pin to taskbar\", or drag it onto the taskbar.");
      });
      info(pinnedNow
               ? L"Status: pinned. Clicking the taskbar icon toggles the launcher."
               : L"Status: not pinned yet. The unpinned button already opens the launcher; "
                 L"pinning keeps it visible while TaskTile is not running.");
      }
      section(L"Data");
      button(Glyph::Folder, L"Open data folder", [this] {
        if (callbacks_.onOpenDataFolder) callbacks_.onOpenDataFolder();
      });
      button(Glyph::Reset, L"Reset all settings", [this] {
        if (callbacks_.onResetDefaults) callbacks_.onResetDefaults();
      });
      break;

    case 1:  // Launcher
      section(L"Behaviour");
      toggle(L"Close after launch", L"Hide the menu as soon as an app is started",
             draft_.closeAfterLaunch, [this](double v) { draft_.closeAfterLaunch = v > 0.5; });
      toggle(L"Close on outside click", L"Dismiss the menu when you click elsewhere",
             draft_.closeOnOutsideClick,
             [this](double v) { draft_.closeOnOutsideClick = v > 0.5; });
      toggle(L"Close on Escape", L"Press Escape to dismiss the menu", draft_.closeOnEscape,
             [this](double v) { draft_.closeOnEscape = v > 0.5; });

      section(L"Size");
      stepper(L"Minimum width", L"Grows by itself when a name needs more room",
              draft_.launcherWidth, 160, 600, 10,
              [this](double v) { draft_.launcherWidth = static_cast<int>(std::lround(v)); });
      stepper(L"Maximum height", L"Taller lists scroll instead of growing",
              draft_.launcherMaxHeight, 160, 1200, 20,
              [this](double v) { draft_.launcherMaxHeight = static_cast<int>(std::lround(v)); });

      break;

    case 2: {  // Appearance
      const int themeIndex = draft_.theme == L"Light" ? 1 : (draft_.theme == L"Dark" ? 2 : 0);
      section(L"Colour");
      segment(L"Theme", L"Follow Windows or force light or dark", {L"System", L"Light", L"Dark"},
              themeIndex, [this](double v) {
                draft_.theme = v < 0.5 ? L"System" : (v < 1.5 ? L"Light" : L"Dark");
              });
      {
        // Four accent modes that behave differently, not four labels for two behaviours.
        const std::vector<std::wstring> modes = {L"Windows", L"Custom", L"Two themes", L"Rotate"};
        int modeIndex = 0;
        if (draft_.colorMode == L"Custom") modeIndex = 1;
        else if (draft_.colorMode == L"PerTheme") modeIndex = 2;
        else if (draft_.colorMode == L"Rotate") modeIndex = 3;
        segment(L"Accent mode", L"Windows follows the system colour", modes, modeIndex,
                [this](double v) {
                  const int index = std::clamp(static_cast<int>(std::lround(v)), 0, 3);
                  draft_.colorMode = index == 1 ? L"Custom"
                                    : index == 2 ? L"PerTheme"
                                    : index == 3 ? L"Rotate"
                                                 : L"Adaptive";
                  // The colour row (and the per-theme pair) only exists in their own mode, so the
                  // page is rebuilt; Layout alone would leave the row out entirely.
                  PostMessage(hwnd_, kRebuildLater, 0, 0);
                  Repaint();
                });

        std::vector<std::wstring> paletteColors;
        BuildPalette(paletteColors, paletteColors);   // colours only
        std::vector<std::wstring> paletteLabels(paletteColors.size(), L"Custom colour");
        auto colorPickerRow = [&](const wchar_t* label, const wchar_t* hint, unsigned current,
                                  std::function<void(unsigned)> setter) {
          int index = 0;
          for (size_t i = 0; i < paletteColors.size(); ++i) {
            if (ColorFromHex(paletteColors[i]) == (current & 0xFFFFFF)) {
              index = static_cast<int>(i);
            }
          }
          picker(label, hint, paletteLabels, paletteColors, index,
                 [setter, paletteColors](double v) {
                   const int i = static_cast<int>(std::lround(v));
                   if (i < 0 || i >= static_cast<int>(paletteColors.size())) return;
                   setter(ColorFromHex(paletteColors[static_cast<size_t>(i)]));
                 });
          controls_.back().onColorPicked = setter;
          controls_.back().colourValue = current & 0xFFFFFF;
        };

        if (draft_.colorMode == L"Adaptive") {
          info(L"The accent comes from Windows: Settings, Personalisation, Colours. Change it there "
               L"and TaskTile follows.");
        } else if (draft_.colorMode == L"Custom") {
          colorPickerRow(L"Accent colour", L"One colour for light and dark", draft_.customAccent,
                         [this](unsigned rgb) {
                           draft_.customAccent = rgb & 0xFFFFFF;
                           draft_.hasCustomAccent = true;
                           draft_.colorMode = L"Custom";
                         SyncAccentRows(rgb);
                         });
        } else if (draft_.colorMode == L"PerTheme") {
          colorPickerRow(L"Accent in dark", L"Used while the dark theme is active",
                         draft_.customAccent, [this](unsigned rgb) {
                           draft_.customAccent = rgb & 0xFFFFFF;
                           draft_.hasCustomAccent = true;
                           draft_.colorMode = L"PerTheme";
                         SyncAccentRows(rgb);
                         });
          colorPickerRow(L"Accent in light", L"Used while the light theme is active",
                         draft_.customAccentLight, [this](unsigned rgb) {
                           draft_.customAccentLight = rgb & 0xFFFFFF;
                           draft_.colorMode = L"PerTheme";
                         SyncAccentRows(rgb);
                         });
        } else {
          colorPickerRow(L"Starting colour", L"The hue drifts from here", draft_.customAccent,
                         [this](unsigned rgb) {
                           draft_.customAccent = rgb & 0xFFFFFF;
                           draft_.hasCustomAccent = true;
                           draft_.colorMode = L"Rotate";
                         SyncAccentRows(rgb);
                         });
          slider(L"Drift speed", L"Hue turns per second", draft_.accentRotateSpeed, 0.05, 1.5,
                 [this](double v) { draft_.accentRotateSpeed = v; });
        }
      }
      section(L"Type");
      fontRow(L"Interface font", L"Face used by the whole interface", draft_.appFontFamily, false,
              [this](const std::wstring& family) { draft_.appFontFamily = family; });
      fontRow(L"Item name font", L"Face for the names in the shutter", draft_.launcherItemFontFamily,
              true, [this](const std::wstring& family) { draft_.launcherItemFontFamily = family; });
      // The window's own type controls, listed once, right after the two face pickers.
      stepper(L"Settings text size", L"Scale for the text of this window only",
              std::lround(draft_.uiTextScale * 100.0), 85, 145, 5, [this](double v) {
                draft_.uiTextScale = static_cast<double>(std::lround(v)) / 100.0;
              });
      {
        const std::vector<std::wstring> weights = {L"Light", L"Regular", L"Medium", L"Semibold",
                                                   L"Bold"};
        const int weightIndex = std::clamp((draft_.uiTextWeight - 300) / 100, 0, 4);
        segment(L"Settings text weight", L"How heavy the labels of this window read", weights,
                weightIndex, [this](double v) {
                  const int index = std::clamp(static_cast<int>(std::lround(v)), 0, 4);
                  draft_.uiTextWeight = 300 + index * 100;
                });
      }
      stepper(L"Item font size", L"Text size of every entry", draft_.launcherItemFontSize, 11, 26, 1,
              [this](double v) { draft_.launcherItemFontSize = static_cast<int>(std::lround(v)); });
      stepper(L"Item icon size", L"Icon size of every entry, up to 96", draft_.launcherItemIconSize,
              16, 96, 2, [this](double v) {
                draft_.launcherItemIconSize = static_cast<int>(std::lround(v));
              });

      section(L"Scroll bar");
      {
        // Three modes, the same shape as the accent row: neutral, the accent, or a colour you pick.
        const std::vector<std::wstring> barModes = {L"Auto", L"Accent", L"Custom"};
        const int barMode = draft_.scrollbarColorMode == L"Accent" ? 1
                            : draft_.scrollbarColorMode == L"Custom" ? 2
                                                                     : 0;
        segment(L"Scroll bar colour", L"Neutral by default, the accent, or a colour you pick",
                barModes, barMode, [this](double v) {
                  const int index = std::clamp(static_cast<int>(std::lround(v)), 0, 2);
                  draft_.scrollbarColorMode = index == 1 ? L"Accent"
                                              : index == 2 ? L"Custom"
                                                           : L"Auto";
                  // Leaving Custom drops any override, so coming back to Custom starts from the
                  // accent again instead of a stale colour picked long ago.
                  if (index != 2) draft_.scrollbarFollowAccent = true;
                  // The colour row below this switch only exists in Custom, so the page has to be
                  // rebuilt: Layout alone can only move controls that are already there.
                  PostMessage(hwnd_, kRebuildLater, 0, 0);
                  Repaint();
                });
      }
      if (draft_.scrollbarColorMode == L"Custom") {
        // The bar colour starts out tied to the accent (it shows and follows whatever accent is in
        // force). Picking a colour in THIS row only moves the bar: it clears the tie and leaves the
        // accent of the interface alone - changing the accent stays the job of the accent rows.
        const unsigned accentNow = Theme::Instance().Accent() & 0xFFFFFF;
        if (draft_.scrollbarFollowAccent) draft_.scrollbarColor = accentNow;
        const unsigned barNow = draft_.scrollbarColor & 0xFFFFFF;
        std::vector<std::wstring> barColors;
        BuildPalette(barColors, barColors);
        const std::vector<std::wstring> barLabels(barColors.size(), L"Custom colour");
        int barIndex = 0;
        for (size_t i = 0; i < barColors.size(); ++i) {
          if (ColorFromHex(barColors[i]) == barNow) barIndex = static_cast<int>(i);
        }
        picker(L"Bar colour", L"The colour the bar is drawn in", barLabels, barColors, barIndex,
               [this, barColors](double v) {
                 const int i = static_cast<int>(std::lround(v));
                 if (i < 0 || i >= static_cast<int>(barColors.size())) return;
                 const unsigned rgb = ColorFromHex(barColors[static_cast<size_t>(i)]);
                 draft_.scrollbarColor = rgb;
                 draft_.scrollbarColorMode = L"Custom";
                 draft_.scrollbarFollowAccent = false;
                 PostMessage(hwnd_, kRebuildLater, 0, 0);
               });
        controls_.back().onColorPicked = [this](unsigned rgb) {
          draft_.scrollbarColor = rgb & 0xFFFFFF;
          draft_.scrollbarColorMode = L"Custom";
          draft_.scrollbarFollowAccent = false;
          for (Control& c : controls_) {
            if (c.kind == Kind::Picker && c.label == L"Bar colour") c.colourValue = rgb & 0xFFFFFF;
          }
          Repaint();
        };
        controls_.back().colourValue = barNow;
      }
      stepper(L"Scroll bar opacity", L"How strongly the bar reads against the panel",
              draft_.scrollbarOpacity, 10, 100, 5,
              [this](double v) { draft_.scrollbarOpacity = static_cast<int>(std::lround(v)); });
      stepper(L"Scroll bar glow", L"Soft halo around the bar; 0 turns it off",
              draft_.scrollbarGlow, 0, 100, 5,
              [this](double v) { draft_.scrollbarGlow = static_cast<int>(std::lround(v)); });
      stepper(L"Scroll bar width", L"Thickness in logical pixels", draft_.scrollbarWidth, 2, 8, 1,
              [this](double v) { draft_.scrollbarWidth = static_cast<int>(std::lround(v)); });

      section(L"Glow and shape");
      toggle(L"Glow", L"Soft accent halo around the shutter and its rows", draft_.glowEnabled,
             [this](double v) { draft_.glowEnabled = v > 0.5; });
      slider(L"Glow intensity", L"Strength of the halo", draft_.glowIntensity, 0.0, 1.0,
             [this](double v) { draft_.glowIntensity = v; });
      slider(L"Transparency", L"Lower values are more see-through", draft_.transparency, 0.3, 1.0,
             [this](double v) { draft_.transparency = v; });
      slider(L"Corner radius", L"Rounding of the panel and its rows", draft_.cornerRadius, 0, 28,
             [this](double v) { draft_.cornerRadius = static_cast<int>(std::lround(v)); });
      break;
    }

    case 3:  // Animation
      section(L"Motion");
      toggle(L"Animate the shutter", L"Unroll it instead of snapping it open", draft_.animationEnabled,
             [this](double v) { draft_.animationEnabled = v > 0.5; });
      {
        const std::vector<std::wstring> styles = {L"Curtain", L"Slide", L"Pop",
                                                  L"Spring",  L"Bloom", L"Glide",
                                                  L"Fade"};
        int index = 0;
        for (size_t i = 0; i < styles.size(); ++i) {
          if (styles[i] == draft_.launcherAnimation) index = static_cast<int>(i);
        }
        segment(L"Style", L"Pick one: it plays once so you can see it", styles, index,
                [this, styles](double v) {
                  const int i = v < 0 ? 0 : static_cast<int>(v);
                  if (i >= 0 && static_cast<size_t>(i) < styles.size()) {
                    draft_.launcherAnimation = styles[static_cast<size_t>(i)];
                    // Show it: the preview shutter replays its opening with the new style.
                    if (callbacks_.onSettingsPreview) callbacks_.onSettingsPreview(draft_);
                    if (callbacks_.onPreviewAnimation) callbacks_.onPreviewAnimation();
                  }
                });
      }
      stepper(L"Duration", L"Milliseconds for the move; longer makes the style easier to see",
              draft_.animationDuration, 40, 300, 10,
              [this](double v) { draft_.animationDuration = static_cast<int>(std::lround(v)); });
      break;

    case 4:  // Position
      section(L"Placement");
      toggle(L"Automatic taskbar detection", L"Anchor the tile to the taskbar edge",
             draft_.automaticTaskbarDetection,
             [this](double v) { draft_.automaticTaskbarDetection = v > 0.5; });
      // The floating tile is gone, so its size rows went with it; the shutter's size is in Launcher.
      section(L"Offset");
      stepper(L"Horizontal offset", L"Positive values move the tile right", draft_.offsetX, -400,
              400, 4, [this](double v) { draft_.offsetX = static_cast<int>(std::lround(v)); });
      stepper(L"Vertical offset", L"Positive values move the tile down", draft_.offsetY, -400, 400,
              4, [this](double v) { draft_.offsetY = static_cast<int>(std::lround(v)); });
      button(Glyph::Move, L"Reposition now", [this] {
        if (callbacks_.onReposition) callbacks_.onReposition();
      });
      break;

    case 5:  // Performance
      section(L"Icons");
      toggle(L"Icon cache", L"Reuse extracted icons instead of re-reading files",
             draft_.iconCacheEnabled, [this](double v) { draft_.iconCacheEnabled = v > 0.5; });
      stepper(L"Cache size", L"Maximum number of cached icons", draft_.maxIconCacheSize, 8, 512, 8,
              [this](double v) {
                draft_.maxIconCacheSize = static_cast<int>(std::lround(v));
              });
      toggle(L"Lazy icon loading", L"Extract icons only when they are first shown",
             draft_.lazyIconLoading, [this](double v) { draft_.lazyIconLoading = v > 0.5; });
      button(Glyph::Trash, clearCacheFlash_ ? L"Icon cache cleared" : L"Clear icon cache", [this] {
        if (callbacks_.onClearIconCache) callbacks_.onClearIconCache();
        // The clear itself is over in a frame; hold the answer on the button long enough to read.
        clearCacheFlash_ = true;
        SetTimer(hwnd_, kClearCacheTimerId, 1600, nullptr);
        PostMessageW(hwnd_, kRebuildLater, 0, 0);
      });
      section(L"Background work");
      info(L"TaskTile never polls. Idle CPU stays at zero because every update is driven by a "
           L"Windows message, and the tile only repaints while you are interacting with it.");
      break;

    case 6: {  // Applications
      const int screens = std::max(1, callbacks_.onScreenCount ? callbacks_.onScreenCount() : 1);
      addToPage_ = std::clamp(addToPage_, 0, screens - 1);
      const std::vector<Callbacks::ManageEntry> entries =
          callbacks_.onManageList ? callbacks_.onManageList() : std::vector<Callbacks::ManageEntry>();
      // Screens first: one row each, with how many applications it holds. Clicking a row makes that
      // screen the one being managed, and the highlighted one is where new entries land.
      section(L"Screens");
      {
        Control c;
        c.kind = Kind::ScreenList;
        c.label = L"Screens";
        c.hint = L"Click a screen to manage it; the highlighted one takes new entries";
        c.value = addToPage_;
        for (int i = 0; i < screens; ++i) {
          int count = 0;
          for (const Callbacks::ManageEntry& entry : entries) {
            if (entry.page == i) ++count;
          }
          c.options.push_back(L"Screen " + std::to_wstring(i + 1));
          c.pages.push_back(count);
        }
        controls_.push_back(std::move(c));
      }
      section((L"Manage on Screen " + std::to_wstring(addToPage_ + 1)).c_str());
      button(Glyph::Plus, L"Add applications\u2026", [this] {
        if (callbacks_.onAddApplications) callbacks_.onAddApplications(addToPage_);
      });
      button(Glyph::Folder, L"Add folders\u2026", [this] {
        if (callbacks_.onAddFolders) callbacks_.onAddFolders(addToPage_);
      });
      // Only the entries of the screen selected above: what is listed is what that screen holds, so
      // adding, moving, reordering and removing all read as working on this one screen.
      section((L"Installed on Screen " + std::to_wstring(addToPage_ + 1)).c_str());
      std::vector<int> rows;
      for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
        if (entries[static_cast<size_t>(i)].page == addToPage_) rows.push_back(i);
      }
      if (rows.empty()) {
        // Not decoration: the row invites files in, so a click opens the same picker as the buttons
        // above instead of doing nothing at all.
        // The empty screen says so, and a click opens the same picker as the Add button above.
        const std::wstring empty =
            entries.empty() ? std::wstring(L"Nothing yet - drop files or folders on this window")
                            : L"Nothing on Screen " + std::to_wstring(addToPage_ + 1) +
                                  L" yet - drop files or add applications";
        button(Glyph::Info, empty.c_str(), [this] {
          if (callbacks_.onAddApplications) callbacks_.onAddApplications(addToPage_);
        });
      } else {
        Control c;
        c.kind = Kind::AppList;
        c.label = L"Applications";
        c.hint = L"Drag a row to reorder, click the badge to move it to the next screen, click the "
                 L"cross to remove it";
        // A row can be removed from under the selection, and the list is rebuilt from the
        // callback, so the stored index is clamped here - the one place every path passes through.
        manageIndex_ = std::clamp(manageIndex_, 0, static_cast<int>(rows.size()) - 1);
        c.value = manageIndex_;
        c.rowToEntry = rows;
        for (int index : rows) {
          const Callbacks::ManageEntry& entry = entries[static_cast<size_t>(index)];
          c.options.push_back(entry.name);
          c.paths.push_back(entry.iconPath);
          c.iconIndexes.push_back(entry.iconIndex);
          c.pages.push_back(entry.page);
        }
        controls_.push_back(std::move(c));
      }

      // Its own section under the list: the four commands of the shutter's bar.
      section(L"Command bar");
      {
        Control c;
        c.kind = Kind::CommandBar;
        c.label = L"Order of the four commands";
        c.hint = L"Drag one chip onto another to swap them";
        controls_.push_back(std::move(c));
      }
      break;
    }

    case 8:  // About
      info(PageStats());
      button(Glyph::Power, L"Exit TaskTile", [this] {
        if (callbacks_.onExit) callbacks_.onExit();
      });
      break;

    case 7: {  // Screens
      section(L"Shutter screens");
      stepper(L"Screens", L"How many shutters the pager moves between", draft_.launcherPageCount, 1, 9, 1,
              [this](double v) {
                draft_.launcherPageCount = std::clamp(static_cast<int>(std::lround(v)), 1, 9);
                draft_.launcherPage = std::clamp(draft_.launcherPage, 0, draft_.launcherPageCount - 1);
              });
      toggle(L"Reopen on the last screen",
             L"Off: every opening starts on the first screen. On: it comes back where it closed.",
             draft_.keepLastPage, [this](double v) { draft_.keepLastPage = v > 0.5; });
      toggle(L"Beads under the buttons",
             L"Off: the page beads float in their own strip above the shutter. On: they move inside "
             L"the shutter, under the four command buttons at its foot.",
             draft_.pagerAtBottom ? 1.0 : 0.0,
             [this](double v) { draft_.pagerAtBottom = v > 0.5; });
      section(L"Page indicator");
      {
        // The same colour sheet the accent row opens: the beads take their own colour, and every
        // card below repaints with it while the wheel is moving.
        std::vector<std::wstring> beadColors;
        BuildPalette(beadColors, beadColors);   // colours only
        std::vector<std::wstring> beadLabels(beadColors.size(), L"Custom colour");
        const unsigned current =
            draft_.pagerColour != 0 ? draft_.pagerColour : draft_.customAccent;
        int beadIndex = 0;
        for (size_t i = 0; i < beadColors.size(); ++i) {
          if (ColorFromHex(beadColors[i]) == (current & 0xFFFFFF)) beadIndex = static_cast<int>(i);
        }
        picker(L"Bead colour", L"The bead of the screen you are on", beadLabels, beadColors,
               beadIndex, [this, beadColors](double v) {
                 const int i = static_cast<int>(std::lround(v));
                 if (i < 0 || i >= static_cast<int>(beadColors.size())) return;
                 draft_.pagerColour = ColorFromHex(beadColors[static_cast<size_t>(i)]) & 0xFFFFFF;
                 SyncBeadRow(draft_.pagerColour);
                 ReportBeadColour();
                 Commit();   // the shutter and the cards follow the pick at once
                 Repaint();
               });
        controls_.back().onColorPicked = [this](unsigned rgb) {
          draft_.pagerColour = rgb & 0xFFFFFF;
          SyncBeadRow(draft_.pagerColour);
          ReportBeadColour();
          Commit();
          Repaint();
        };
        controls_.back().colourValue = current & 0xFFFFFF;
      }
      Control grid;
      grid.kind = Kind::PagerCard;
      grid.label = L"Design";
      grid.value = static_cast<double>(std::max(0, PagerStyleIndex(draft_.pagerStyle)));
      controls_.push_back(std::move(grid));
      info(L"Shown whenever the shutter holds more than one screen, above it or under the command "
           L"buttons. Clicking a glass bead switches screens; the wheel and Page Up / Page Down do "
           L"the same.");
      break;
    }

    default:
      break;
  }
}

std::wstring SettingsWindow::PageStats() const {
  std::wstringstream stream;
  stream << L"TaskTile 1.0.0  -  a floating launcher that keeps the Windows taskbar clean.\n";
  stream << L"Typeface: " << Gfx::FontStatus() << L"\n\n";
  stream << L"Executable:  " << ExePath().wstring() << L"\n";
  stream << L"Data folder: " << ExeDir().wstring() << L"\\Data\n";
  if (callbacks_.onStatsText) stream << L"\n" << callbacks_.onStatsText();
  return stream.str();
}

ID2D1Bitmap* SettingsWindow::ListIcon(const std::wstring& path, int index, int sizePx) {
  if (icons_ == nullptr || path.empty() || canvas_ == nullptr) return nullptr;
  const std::wstring key =
      ToLower(path) + L"#" + std::to_wstring(index) + L"#" + std::to_wstring(sizePx);
  const auto found = listBitmaps_.find(key);
  if (found != listBitmaps_.end()) return found->second.Get();
  const IconPixels* pixels = icons_->Get(path, index, sizePx);
  ComPtr<ID2D1Bitmap> bitmap;
  if (pixels != nullptr) bitmap = BitmapFromPixels(canvas_.Get(), *pixels);
  listBitmaps_.emplace(key, bitmap);
  return bitmap.Get();
}

namespace {
}  // namespace

void SettingsWindow::SyncAccentRows(unsigned accent) {
  // The bar colour is tied to the accent, so every accent-driven row reads the same number and the
  // scroll bar follows a drag without waiting for the page to be rebuilt.
  accent &= 0xFFFFFF;
  for (Control& c : controls_) {
    if (c.kind != Kind::Picker || !c.onColorPicked) continue;
    if (c.label == L"Accent colour" || c.label == L"Accent in dark" ||
        c.label == L"Accent in light" || c.label == L"Starting colour") {
      c.colourValue = accent;
    }
    if (c.label == L"Bar colour" && draft_.scrollbarFollowAccent) {
      // Only while the bar is still tied to the accent; once a bar colour of its own was picked
      // this row keeps it, and dragging the accent no longer drags the bar along.
      c.colourValue = accent;
      if (draft_.scrollbarColorMode == L"Custom") draft_.scrollbarColor = accent;
    }
  }
}

void SettingsWindow::OpenColourPicker(int index) {
  openPicker_ = index;
  pickerJustOpened_ = true;
  pickerScroll_ = 0;
  if (index < 0 || static_cast<size_t>(index) >= controls_.size()) return;
  Control& opening = controls_[static_cast<size_t>(index)];
  const bool colourRow = !opening.optionGlyphs.empty() && !opening.optionGlyphs[0].empty() &&
                         opening.optionGlyphs[0][0] == L'#';
  if (!colourRow) {
    if (logger_ != nullptr) {
      logger_(L"Picker: \"" + opening.label + L"\" flyout with " +
              std::to_wstring(opening.options.size()) + L" options.");
    }
    return;
  }
  cpInit(opening.colourValue);
  cpApply_ = opening.onColorPicked;

  const float k = std::max(1.0f, textScale_);
  auto M = [this, k](float ref) {
    return Scale(static_cast<int>(std::lround(ref * 0.46f * k)), dpi_);
  };
  const int panelH = M(700) + M(30) * 2;   // same arithmetic cpLayout uses
  RECT client{};
  if (hwnd_ != nullptr) GetClientRect(hwnd_, &client);
  const int gap = Scale(4, dpi_);
  const int limit = static_cast<int>(client.bottom) - Scale(8, dpi_);

  // The sheet belongs under the button that opened it. It is tall, so when the row sits too low
  // the page scrolls up first to make room, instead of the sheet climbing over its own row.
  int top = controls_[static_cast<size_t>(index)].rect.bottom + gap;
  if (top + panelH > limit) {
    const int shortfall = top + panelH - limit;
    const int target = std::min(maxScroll_, scroll_ + shortfall);
    if (target > scroll_) {
      scroll_ = target;
      Layout();   // rewrites every row rect at the new offset
      top = controls_[static_cast<size_t>(index)].rect.bottom + gap;
    }
  }
  if (top + panelH > limit) {
    // Still no room (a very short page): open above the row rather than over it.
    const int above = controls_[static_cast<size_t>(index)].rect.top - gap - panelH;
    if (above >= Scale(8, dpi_)) top = above;
  }
  controlRightForPicker_ = controls_[static_cast<size_t>(index)].rect.right;
  controlBottomForPicker_ = top;
  cpLayout(controlRightForPicker_, controlBottomForPicker_);
}

bool SettingsWindow::HandlePickerMouse(UINT message, LPARAM lParam) {
  const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
  if (message == WM_LBUTTONDOWN) {
    if (openPicker_ < 0) {
      const int index = HitTest(pt);
      if (index < 0 || controls_[static_cast<size_t>(index)].kind != Kind::Picker) return false;
      // A click on the + belongs to the add button, not to opening the list.
      if (controls_[static_cast<size_t>(index)].hasAddButton &&
          PtInRect(&controls_[static_cast<size_t>(index)].addRect, pt)) {
        return false;
      }
      OpenColourPicker(index);
      Repaint();
      return true;
    }
    if (static_cast<size_t>(openPicker_) >= controls_.size()) {
      if (logger_ != nullptr) {
        logger_(L"Picker: closed, cursor " + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) + L".");
      }
      openPicker_ = -1;
      Repaint();
      return true;
    }
    // The up that ends the opening click belongs to the row above the box, not to the box itself.
    // Clearing this on every message did not work: the pointer moves between the down and the up,
    // so the move wiped the flag and the up closed the list anyway.
    if (message == WM_LBUTTONUP && pickerJustOpened_) {
      pickerJustOpened_ = false;
      return true;
    }
    {
      const Control& opening = controls_[static_cast<size_t>(openPicker_)];
      const bool colourRow = !opening.optionGlyphs.empty() && !opening.optionGlyphs[0].empty() &&
                             opening.optionGlyphs[0][0] == L'#';
      if (colourRow && cpActive_) {
        if (HandleColourPickerMouse(message, lParam)) return true;
      }
    }
    // A click on the spectrum picks a colour directly, not a chip.
    if (PtInRect(&pickerStrip_, pt)) {
      const float height = static_cast<float>(pickerStrip_.bottom - pickerStrip_.top);
      const float hue = height > 0.0f ? (static_cast<float>(pt.y) - pickerStrip_.top) / height : 0.0f;
      Control& control = controls_[static_cast<size_t>(openPicker_)];
      const std::function<void(unsigned)> pick = control.onColorPicked;
      openPicker_ = -1;
      if (pick) pick(ColorFromHsv(std::clamp(hue, 0.0f, 0.999f), 0.78f, 0.82f));
      PostMessage(hwnd_, kCommitLater, 0, 0);
      Repaint();
      return true;
    }
    // A flyout is open: choose an item, or close it.
    for (size_t i = 0; i < pickerItems_.size(); ++i) {
      if (!PtInRect(&pickerItems_[i], pt)) continue;
      const int chosenControl = openPicker_;
      const size_t option = static_cast<size_t>(pickerScroll_) + i;
      if (chosenControl >= 0 && static_cast<size_t>(chosenControl) < controls_.size() &&
          option < controls_[static_cast<size_t>(chosenControl)].options.size()) {
        // Hand the selection to the deferred handler: building the value here and applying it there
        // keeps this click handler free of any callback into the app.
        pendingPicker_ = chosenControl;
        pendingPickerValue_ = static_cast<double>(option);
        PostMessage(hwnd_, kCommitLater, 0, 0);
      }
      if (logger_ != nullptr) {
        logger_(L"Picker: closed, cursor " + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) + L".");
      }
      openPicker_ = -1;
      Repaint();
      return true;
    }
    if (!PtInRect(&pickerBox_, pt)) {
      openPicker_ = -1;
      Repaint();
    }
    return true;
  }
  if (openPicker_ >= 0 && static_cast<size_t>(openPicker_) < controls_.size()) {
    const Control& opening = controls_[static_cast<size_t>(openPicker_)];
    const bool colourRow = !opening.optionGlyphs.empty() && !opening.optionGlyphs[0].empty() &&
                           opening.optionGlyphs[0][0] == L'#';
    if (colourRow && cpActive_ && HandleColourPickerMouse(message, lParam)) return true;
  }
  if (message == WM_MOUSEMOVE && openPicker_ >= 0) {
    int hover = -1;
    for (size_t i = 0; i < pickerItems_.size(); ++i) {
      if (PtInRect(&pickerItems_[i], pt)) hover = static_cast<int>(i);
    }
    if (hover != pickerHover_) {
      pickerHover_ = hover;
      Repaint();
    }
    return true;
  }
  return false;
}


namespace {

struct Hsv {
  float h = 0.0f, s = 0.0f, v = 0.0f;
};

Hsv HsvFromRgb(unsigned rgb) {
  const float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
  const float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
  const float b = static_cast<float>(rgb & 0xFF) / 255.0f;
  const float maxValue = std::max({r, g, b});
  const float minValue = std::min({r, g, b});
  const float delta = maxValue - minValue;
  Hsv out;
  out.v = maxValue;
  out.s = maxValue <= 0.0001f ? 0.0f : delta / maxValue;
  if (delta > 0.0001f) {
    float hue = 0.0f;
    if (maxValue == r) {
      hue = std::fmod((g - b) / delta, 6.0f);
    } else if (maxValue == g) {
      hue = (b - r) / delta + 2.0f;
    } else {
      hue = (r - g) / delta + 4.0f;
    }
    out.h = hue / 6.0f;
    if (out.h < 0.0f) out.h += 1.0f;
  }
  return out;
}

// Fills a rounded rectangle with a top-to-bottom two-stop gradient. Used for the section slabs and
// the segment pills, where a flat fill reads as a sticker while a soft vertical ramp reads as a key.
void FillGradientRoundRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius,
                           const ColorF& top, const ColorF& bottom, bool horizontal = false) {
  if (rt == nullptr) return;
  D2D1_GRADIENT_STOP stops[2] = {{0.0f, D2D1::ColorF(top.r, top.g, top.b, top.a)},
                                 {1.0f, D2D1::ColorF(bottom.r, bottom.g, bottom.b, bottom.a)}};
  ComPtr<ID2D1GradientStopCollection> collection;
  ComPtr<ID2D1LinearGradientBrush> brush;
  if (FAILED(rt->CreateGradientStopCollection(stops, 2, &collection)) ||
      FAILED(rt->CreateLinearGradientBrush(
          horizontal ? D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                           D2D1::Point2F(rect.right, rect.top))
                     : D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                           D2D1::Point2F(rect.left, rect.bottom)),
          collection.Get(), &brush))) {
    FillRoundRect(rt, rect, radius, top);
    return;
  }
  rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush.Get());
}

// The two palettes the picker starts with, straight from the reference design.
const unsigned kRecentSeed[] = {0x2454C5, 0xE600B8, 0x8755C5, 0xF0440A, 0x00D99A,
                                0xF39A00, 0xF0E000, 0x9900E8, 0x32E600};
const unsigned kBrandSeed[] = {0x1717C9, 0x4866E8, 0xF3F3F3, 0x8296C1, 0xF20B43,
                               0xA72B4C, 0x5155B5, 0x9994A6, 0x050505};

}  // namespace

void SettingsWindow::cpInit(unsigned rgb) {
  const Hsv hsv = HsvFromRgb(rgb & 0xFFFFFF);
  cpHue_ = hsv.h;
  cpSat_ = hsv.s;
  cpVal_ = hsv.v;
  cpActive_ = true;
  cpDrag_ = 0;
  cpMode_ = 0;
  cpExpandRecent_ = false;
  cpExpandBrand_ = false;
  cpCopiedAt_ = 0;
  if (cpRecentCount_ == 0) {
    for (unsigned colour : kRecentSeed) cpRecent_[cpRecentCount_++] = colour;
    for (unsigned colour : kBrandSeed) cpBrand_[cpBrandCount_++] = colour;
  }
}

unsigned SettingsWindow::cpRgb() const {
  return ColorFromHsv(cpHue_, cpSat_, cpVal_);
}

void SettingsWindow::cpSetRgb(unsigned rgb) {
  const Hsv hsv = HsvFromRgb(rgb & 0xFFFFFF);
  // A grey has no hue of its own: keep the one the wheel is at, or the marker would jump to red.
  if (hsv.s > 0.0001f) cpHue_ = hsv.h;
  cpSat_ = hsv.s;
  cpVal_ = hsv.v;
}

void SettingsWindow::cpRemember(unsigned rgb) {
  rgb &= 0xFFFFFF;
  int found = -1;
  for (int i = 0; i < cpRecentCount_; ++i) {
    if (cpRecent_[i] == rgb) found = i;
  }
  if (found == 0) return;
  int count = cpRecentCount_;
  if (found > 0) {
    for (int i = found; i > 0; --i) cpRecent_[i] = cpRecent_[i - 1];
  } else {
    count = std::min(18, cpRecentCount_ + 1);
    for (int i = count - 1; i > 0; --i) cpRecent_[i] = cpRecent_[i - 1];
  }
  cpRecent_[0] = rgb;
  cpRecentCount_ = count;
}

void SettingsWindow::cpLayout(int right, int top) {
  const float k = std::max(1.0f, textScale_);
  // Every number below is measured from the reference sheet (1131 x 782 content box) and scaled.
  auto M = [this, k](float ref) {
    return Scale(static_cast<int>(std::lround(ref * 0.46f * k)), dpi_);
  };
  // Breathing room between the content and the panel edge. The reference sheet was cropped tight
  // (swatches literally touched x=0 and the ring touched the right border), which looks cramped in
  // a floating popup, so the slab grows by this margin on every side and the content sits inside.
  const int padX = M(40);
  const int padY = M(30);
  const int panelW = M(1131) + padX * 2;
  // The slab ends under the brand palette: the footer (show more, Add Palette, Pantone) is gone.
  const int panelH = M(700) + padY * 2;
  cpPanel_ = RECT{right - panelW, top, right, top + panelH};
  const int left = cpPanel_.left + padX;
  const int panelTop = cpPanel_.top + padY;

  // RGB rows: 11px track at x 107..431, pitch 70, value column on the right.
  for (int i = 0; i < 3; ++i) {
    const int trackTop = panelTop + M(129) + i * M(70);
    cpSliders_[i] = RECT{left + M(107), trackTop, left + M(431), trackTop + M(11)};
    cpValueBox_[i] = RECT{left + M(455), trackTop - M(14), left + M(515), trackTop + M(25)};
  }

  // "Last Colors" / "My Brand Palette": 48px circles, 57px pitch, first centre at x 25.
  cpRecentRects_.clear();
  cpBrandRects_.clear();
  cpRecentTitle_ = RECT{left + M(25), panelTop + M(380), left + M(420), panelTop + M(412)};
  const int recentRows = cpExpandRecent_ ? 2 : 1;
  for (int row = 0; row < recentRows; ++row) {
    for (int col = 0; col < 9; ++col) {
      const int cx = left + M(25) + col * M(57);
      const int cy = panelTop + M(470) + row * M(63);
      cpRecentRects_.push_back(RECT{cx - M(24), cy - M(24), cx + M(24), cy + M(24)});
    }
  }
  cpRecentMore_ = RECT{left + M(420), panelTop + M(510) + (recentRows - 1) * M(63),
                       left + M(511), panelTop + M(538) + (recentRows - 1) * M(63)};
  const int brandY = panelTop + M(557) + (recentRows - 1) * M(63);
  cpBrandTitle_ = RECT{left + M(25), brandY, left + M(500), brandY + M(32)};
  const int brandRows = cpExpandBrand_ ? 2 : 1;
  for (int row = 0; row < brandRows; ++row) {
    for (int col = 0; col < 9; ++col) {
      const int cx = left + M(25) + col * M(57);
      const int cy = brandY + M(88) + row * M(63);
      cpBrandRects_.push_back(RECT{cx - M(24), cy - M(24), cx + M(24), cy + M(24)});
    }
  }
  cpBrandMore_ = RECT{left + M(420), brandY + M(130) + (brandRows - 1) * M(63),
                      left + M(511), brandY + M(158) + (brandRows - 1) * M(63)};
  cpAddPalette_ = RECT{left, brandY + M(188), left + M(230), brandY + M(226)};

  // Right column: wheel centred at (865, 434); ring 262.5 outer / 187.5 inner; disc 166.5.
  cpCx_ = static_cast<float>(left + M(855));
  cpCy_ = static_cast<float>(panelTop + M(434));
  cpOuter_ = static_cast<float>(M(262.5f));
  cpInner_ = static_cast<float>(M(187.5f));
  cpDiscR_ = static_cast<float>(M(166.5f));
  cpInscribed_ = cpDiscR_ * 0.7071f;
  cpSquare_ = RECT{static_cast<int>(cpCx_ - cpInscribed_), static_cast<int>(cpCy_ - cpInscribed_),
                   static_cast<int>(cpCx_ + cpInscribed_), static_cast<int>(cpCy_ + cpInscribed_)};
  cpPreview_ = RECT{left + M(1018), panelTop + M(67), left + M(1018) + M(72), panelTop + M(67) + M(72)};
  cpHexBox_ = RECT{left + M(890), panelTop + M(300), left + M(1200), panelTop + M(420)};
  cpTabs_[0] = RECT{left + M(878), panelTop + M(744), left + M(982), panelTop + M(788)};
  cpTabs_[1] = RECT{left + M(992), panelTop + M(744), left + M(1128), panelTop + M(788)};

  // A panel opened near the bottom of the window shifts up instead of running off it.
  RECT client{};
  if (hwnd_ != nullptr) GetClientRect(hwnd_, &client);
  const int limit = static_cast<int>(client.bottom) - Scale(8, dpi_);
  const int shift = cpPanel_.bottom > limit ? cpPanel_.bottom - limit : 0;
  if (shift > 0) {
    auto up = [shift](RECT& r) {
      r.top -= shift;
      r.bottom -= shift;
    };
    up(cpPanel_);
    up(cpPreview_);
    up(cpHexBox_);
    up(cpSquare_);
    up(cpRecentMore_);
    up(cpBrandMore_);
    up(cpAddPalette_);
    up(cpRecentTitle_);
    up(cpBrandTitle_);
    for (RECT& slider : cpSliders_) up(slider);
    for (RECT& box : cpValueBox_) up(box);
    for (RECT& swatch : cpRecentRects_) up(swatch);
    for (RECT& swatch : cpBrandRects_) up(swatch);
    for (RECT& tab : cpTabs_) up(tab);
    cpCy_ -= static_cast<float>(shift);
  }

  if (logger_ != nullptr) {
    logger_(L"Colour sheet: panel " + std::to_wstring(cpPanel_.left) + L"," +
            std::to_wstring(cpPanel_.top) + L" " +
            std::to_wstring(cpPanel_.right - cpPanel_.left) + L"x" +
            std::to_wstring(cpPanel_.bottom - cpPanel_.top) + L", square " +
            std::to_wstring(cpSquare_.left) + L"," + std::to_wstring(cpSquare_.top) + L" " +
            std::to_wstring(cpSquare_.right - cpSquare_.left) + L"x" +
            std::to_wstring(cpSquare_.bottom - cpSquare_.top) + L", swatches " +
            std::to_wstring(cpRecentRects_.size()));
  }
}

bool SettingsWindow::HandleColourPickerMouse(UINT message, LPARAM lParam) {
  const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
  auto applyNow = [this]() {
    const unsigned rgb = cpRgb();
    if (cpApply_) cpApply_(rgb);
    // Live preview: push the draft to the app on every step of a drag, so the accent (or the scroll
    // bar colour) changes in the interface right beside the wheel instead of only once the picker
    // closes. The write to disk is already debounced on the app side, so this is cheap enough to
    // run per mouse move.
    Commit();
    Repaint();
  };
  auto setFromPoint = [this, pt]() {
    if (cpDrag_ == 1) {
      const float dx = static_cast<float>(pt.x) - cpCx_;
      const float dy = static_cast<float>(pt.y) - cpCy_;
      float angle = std::atan2(dx, -dy);   // zero at the top, clockwise
      if (angle < 0.0f) angle += 6.2831853f;
      cpHue_ = angle / 6.2831853f;
      return true;
    }
    if (cpDrag_ == 2) {
      // The usable surface is the square inscribed in the circle; the rest of the disc clamps.
      const float half = cpInscribed_;
      cpSat_ = std::clamp((static_cast<float>(pt.x) - (cpCx_ - half)) / (half * 2.0f), 0.0f, 1.0f);
      cpVal_ =
          1.0f - std::clamp((static_cast<float>(pt.y) - (cpCy_ - half)) / (half * 2.0f), 0.0f, 1.0f);
      return true;
    }
    if (cpDrag_ >= 3 && cpDrag_ <= 5) {
      const int channel = cpDrag_ - 3;
      const RECT& track = cpSliders_[channel];
      const float w = static_cast<float>(std::max(1L, track.right - track.left));
      const float t = std::clamp((static_cast<float>(pt.x) - track.left) / w, 0.0f, 1.0f);
      const unsigned value = static_cast<unsigned>(std::lround(t * 255.0f));
      unsigned rgb = cpRgb();
      if (channel == 0) rgb = (rgb & 0x00FFFF) | (value << 16);
      if (channel == 1) rgb = (rgb & 0xFF00FF) | (value << 8);
      if (channel == 2) rgb = (rgb & 0xFFFF00) | value;
      cpSetRgb(rgb);
      return true;
    }
    return false;
  };

  if (message == WM_LBUTTONDOWN) {
    if (!PtInRect(&cpPanel_, pt)) {
      openPicker_ = -1;
      PostMessage(hwnd_, kCommitLater, 0, 0);
      Repaint();
      return true;
    }
    cpDrag_ = 0;
    const float dx = static_cast<float>(pt.x) - cpCx_;
    const float dy = static_cast<float>(pt.y) - cpCy_;
    const float radius = std::sqrt(dx * dx + dy * dy);
    if (radius >= cpInner_ - 1.0f && radius <= cpOuter_ + 4.0f) {
      cpDrag_ = 1;   // the hue ring
    } else if (radius <= cpDiscR_) {
      cpDrag_ = 2;   // the saturation / brightness surface
    } else {
      for (int i = 0; i < 3; ++i) {
        RECT hit = cpSliders_[i];
        InflateRect(&hit, 10, 12);
        if (PtInRect(&hit, pt)) cpDrag_ = 3 + i;
      }
    }
    if (cpDrag_ > 0) {
      SetCapture(hwnd_);
      setFromPoint();
      applyNow();
      return true;
    }
    // Palette swatches.
    for (size_t i = 0; i < cpRecentRects_.size() && i < 18; ++i) {
      if (PtInRect(&cpRecentRects_[i], pt)) {
        cpSetRgb(cpRecent_[i]);
        applyNow();
        return true;
      }
    }
    for (size_t i = 0; i < cpBrandRects_.size() && i < 9; ++i) {
      if (PtInRect(&cpBrandRects_[i], pt)) {
        cpSetRgb(cpBrand_[i]);
        applyNow();
        return true;
      }
    }
    if (PtInRect(&cpHexBox_, pt)) {
      // Clicking the hex value copies it, and the panel says so for a moment.
      wchar_t hex[16]{};
      swprintf_s(hex, L"#%02X%02X%02X", (cpRgb() >> 16) & 0xFF, (cpRgb() >> 8) & 0xFF,
                 cpRgb() & 0xFF);
      if (OpenClipboard(hwnd_)) {
        EmptyClipboard();
        const size_t bytes = (wcslen(hex) + 1) * sizeof(wchar_t);
        if (HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
          if (void* target = GlobalLock(block)) {
            memcpy(target, hex, bytes);
            GlobalUnlock(block);
            SetClipboardData(CF_UNICODETEXT, block);
          }
        }
        CloseClipboard();
      }
      cpCopiedAt_ = GetTickCount();
      Repaint();
      return true;
    }
    return true;
  }
  if (message == WM_MOUSEMOVE && cpDrag_ > 0) {
    if (setFromPoint()) applyNow();
    return true;
  }
  if (message == WM_LBUTTONUP) {
    if (cpDrag_ > 0) {
      cpDrag_ = 0;
      if (GetCapture() == hwnd_) ReleaseCapture();
      cpRemember(cpRgb());
      applyNow();
    }
    // A release over the open wheel belongs to the wheel: falling through would let the inline
    // spectrum strip underneath treat it as a pick and overwrite the colour just chosen.
    return true;
  }
  return false;
}

void SettingsWindow::PaintColourPicker(ID2D1RenderTarget* rt, float s) {
  const ThemePalette& palette = Theme::Instance().Palette();
  const float k = std::max(1.0f, textScale_);
  const float U = 0.46f;   // one reference pixel in DIP (slightly larger than 0.40 for legibility)
  auto M = [this, k](float ref) {
    return static_cast<float>(Scale(static_cast<int>(std::lround(ref * 0.46f * k)), dpi_));
  };
  const unsigned rgb = cpRgb();
  pickerBox_ = cpPanel_;
  pickerItems_.clear();

  const bool dark = palette.dark;
  const unsigned surface = dark ? 0x1C1C1C : 0xF6F6F6;
  const unsigned ink = dark ? 0xF2F2F2 : 0x161616;
  const unsigned dim = dark ? 0x8E8E8E : 0x6A6A6A;

  const D2D1_RECT_F panel = D2D1::RectF(static_cast<float>(cpPanel_.left),
                                        static_cast<float>(cpPanel_.top),
                                        static_cast<float>(cpPanel_.right),
                                        static_cast<float>(cpPanel_.bottom));
  const float panelRadius = 18.0f * s;
  // Soft shadow, then a deep top-to-bottom slab gradient and a hairline edge: the panel should read
  // as a polished object rather than a flat rectangle.
  DrawSoftGlow(rt, D2D1::RectF(panel.left + 3.0f * s, panel.top + 5.0f * s,
                               panel.right - 3.0f * s, panel.bottom + 5.0f * s),
               panelRadius, 8.0f * s, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.55f), 5);
  {
    const float topShade = dark ? 0.108f : 0.972f;
    const float bottomShade = dark ? 0.055f : 0.930f;
    D2D1_GRADIENT_STOP bodyStops[2] = {
        {0.0f, D2D1::ColorF(topShade, topShade, topShade * 1.06f, 1.0f)},
        {1.0f, D2D1::ColorF(bottomShade, bottomShade, bottomShade * 1.05f, 1.0f)}};
    ComPtr<ID2D1GradientStopCollection> stops;
    ComPtr<ID2D1LinearGradientBrush> body;
    if (SUCCEEDED(rt->CreateGradientStopCollection(bodyStops, 2, &stops)) &&
        SUCCEEDED(rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(panel.left, panel.top),
                                                D2D1::Point2F(panel.left, panel.bottom)),
            stops.Get(), &body))) {
      rt->FillRoundedRectangle(D2D1::RoundedRect(panel, panelRadius, panelRadius), body.Get());
    } else {
      FillRoundRect(rt, panel, panelRadius, Rgba(surface, 1.0f));
    }
  }
  StrokeRoundRect(rt, panel, panelRadius, SetAlpha(Rgba(0xFFFFFF, 1.0f), dark ? 0.085f : 0.35f),
                  1.0f);
  // Hairlines that separate the header and the footer from the body.
  FillRoundRect(rt, D2D1::RectF(panel.left + M(40) + M(25), panel.top + M(30) + M(64),
                                panel.right - M(40) - M(25), panel.top + M(30) + M(64) + s),
                0.5f * s, SetAlpha(Rgba(0xFFFFFF, 1.0f), dark ? 0.06f : 0.12f));

  // Content origin sits inside the slab padding; the slab itself keeps its own edges.
  const float left = static_cast<float>(cpPanel_.left) + M(40);
  const float top = static_cast<float>(cpPanel_.top) + M(30);

  // Title.
  DrawLabel(rt, L"Colour Picker", TextFormat(48.0f * U, 300, 0),
            D2D1::RectF(left + M(25), top + M(0), left + M(560), top + M(50)),
            SetAlpha(Rgba(ink, 1.0f), 0.97f));

  // RGB rows. The reference has no round knob: the filled part of the track ends in a capsule cap,
  // the fill runs dark-to-vivid, and the row in hand gets a quiet pill behind its track only.
  static const wchar_t* kChannels[] = {L"R", L"G", L"B"};
  static const unsigned kTint[] = {0xF03A3A, 0x2FBF4A, 0x2F6BF0};
  for (int i = 0; i < 3; ++i) {
    const RECT& track = cpSliders_[i];
    const float trackTop = static_cast<float>(track.top);
    const float trackBottom = static_cast<float>(track.bottom);
    const float radius = (trackBottom - trackTop) / 2.0f;
    if (i == 1) {
      FillRoundRect(rt, D2D1::RectF(left + M(35), trackTop - M(16), left + M(452), trackBottom + M(16)),
                    M(16), Rgba(dark ? 0x2A2A2A : 0xE4E4E4, 1.0f));
    }
    const unsigned value = (rgb >> (16 - i * 8)) & 0xFF;
    DrawLabel(rt, kChannels[i], TextFormat(20.0f * U, 400, 0),
              D2D1::RectF(left + M(10), trackTop - M(14), left + M(44), trackBottom + M(14)),
              SetAlpha(Rgba(ink, 1.0f), 0.88f));
    // Unfilled track.
    FillRoundRect(rt, D2D1::RectF(static_cast<float>(track.left), trackTop,
                                  static_cast<float>(track.right), trackBottom),
                  radius, Rgba(dark ? 0x4C4D52 : 0xC8C8C8, 1.0f));
    StrokeRoundRect(rt, D2D1::RectF(static_cast<float>(track.left), trackTop,
                                    static_cast<float>(track.right), trackBottom),
                    radius, SetAlpha(Rgba(0xFFFFFF, 1.0f), dark ? 0.07f : 0.25f), 1.0f);
    // Filled part, dark at the left end and vivid at the cap.
    const float fraction = static_cast<float>(value) / 255.0f;
    const float knobX = static_cast<float>(track.left) +
                        static_cast<float>(track.right - track.left) * fraction;
    const float capHalf = M(5);
    if (knobX > track.left + 0.5f) {
      const D2D1_RECT_F filled = D2D1::RectF(static_cast<float>(track.left), trackTop,
                                             knobX + capHalf, trackBottom);
      const unsigned darkTint = (static_cast<unsigned>(static_cast<float>((kTint[i] >> 16) & 0xFF) * 0.22f) << 16) |
                                (static_cast<unsigned>(static_cast<float>((kTint[i] >> 8) & 0xFF) * 0.22f) << 8) |
                                static_cast<unsigned>(static_cast<float>(kTint[i] & 0xFF) * 0.22f);
      D2D1_GRADIENT_STOP stops[2] = {
          {0.0f, D2D1::ColorF(static_cast<float>((darkTint >> 16) & 0xFF) / 255.0f,
                              static_cast<float>((darkTint >> 8) & 0xFF) / 255.0f,
                              static_cast<float>(darkTint & 0xFF) / 255.0f, 1.0f)},
          {1.0f, D2D1::ColorF(static_cast<float>((kTint[i] >> 16) & 0xFF) / 255.0f,
                              static_cast<float>((kTint[i] >> 8) & 0xFF) / 255.0f,
                              static_cast<float>(kTint[i] & 0xFF) / 255.0f, 1.0f)}};
      ComPtr<ID2D1GradientStopCollection> collection;
      ComPtr<ID2D1LinearGradientBrush> brush;
      if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &collection)) &&
          SUCCEEDED(rt->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(filled.left, filled.top),
                                                  D2D1::Point2F(filled.right, filled.top)),
              collection.Get(), &brush))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(filled, radius, radius), brush.Get());
      }
      // Capsule cap: slightly taller than the track, with a soft shadow so it sits on the bar.
      FillRoundRect(rt, D2D1::RectF(knobX - capHalf - s, trackTop - M(1.5f), knobX + capHalf + s,
                                    trackBottom + M(4.0f)),
                    capHalf, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.45f));
      FillRoundRect(rt, D2D1::RectF(knobX - capHalf, trackTop - M(2.5f), knobX + capHalf,
                                    trackBottom + M(2.5f)),
                    capHalf, Rgba(0xF6F6F6, 1.0f));
    }
    DrawLabel(rt, std::to_wstring(value), TextFormat(20.0f * U, 400, 2),
              D2D1::RectF(static_cast<float>(cpValueBox_[i].left),
                          static_cast<float>(cpValueBox_[i].top),
                          static_cast<float>(cpValueBox_[i].right),
                          static_cast<float>(cpValueBox_[i].bottom)),
              SetAlpha(Rgba(ink, 1.0f), 0.86f));
  }

  // Section captions.
  DrawLabel(rt, L"Last Colors", TextFormat(30.0f * U, 300, 0),
            D2D1::RectF(static_cast<float>(cpRecentTitle_.left),
                        static_cast<float>(cpRecentTitle_.top),
                        static_cast<float>(cpRecentTitle_.right),
                        static_cast<float>(cpRecentTitle_.bottom)),
            SetAlpha(Rgba(ink, 1.0f), 0.95f));
  DrawLabel(rt, L"My Brand Palette", TextFormat(30.0f * U, 300, 0),
            D2D1::RectF(static_cast<float>(cpBrandTitle_.left),
                        static_cast<float>(cpBrandTitle_.top),
                        static_cast<float>(cpBrandTitle_.right),
                        static_cast<float>(cpBrandTitle_.bottom)),
            SetAlpha(Rgba(ink, 1.0f), 0.95f));

  auto paintSwatch = [&](const RECT& box, unsigned colour) {
    const D2D1_RECT_F chip = D2D1::RectF(static_cast<float>(box.left), static_cast<float>(box.top),
                                         static_cast<float>(box.right),
                                         static_cast<float>(box.bottom));
    const float radius = (chip.right - chip.left) / 2.0f;
    FillRoundRect(rt, chip, radius, Rgba(colour, 1.0f));
    // Glass bead finish: a hairline rim inside, and a thin white ring on the colour in hand.
    StrokeRoundRect(rt, chip, radius, SetAlpha(Rgba(0xFFFFFF, 1.0f), 0.18f), 1.0f);
    if ((colour & 0xFFFFFF) == (rgb & 0xFFFFFF)) {
      StrokeRoundRect(rt, D2D1::RectF(chip.left - 3.0f * s, chip.top - 3.0f * s,
                                      chip.right + 3.0f * s, chip.bottom + 3.0f * s),
                      radius + 3.0f * s, SetAlpha(Rgba(0xFFFFFF, 1.0f), 0.92f), 1.6f * s);
    }
  };
  for (size_t i = 0; i < cpRecentRects_.size() && i < 18; ++i) {
    if (i >= static_cast<size_t>(cpRecentCount_)) break;
    paintSwatch(cpRecentRects_[i], cpRecent_[i]);
  }
  for (size_t i = 0; i < cpBrandRects_.size() && i < 9; ++i) {
    if (i >= static_cast<size_t>(cpBrandCount_)) break;
    paintSwatch(cpBrandRects_[i], cpBrand_[i]);
  }


  // Eyedropper: outline only, 45 degrees, tip lower-left, capsule bulb upper-right, collar between.
  {
    const float side = M(49);
    const float boxLeft = left + M(950);
    const float boxTop = top + M(76);
    const float stroke = 1.05f * s;
    const float sc = side / 24.0f;
    const D2D1_POINT_2F pivot = D2D1::Point2F(12.0f, 12.0f);
    rt->SetTransform(D2D1::Matrix3x2F::Rotation(45.0f, pivot) *
                     D2D1::Matrix3x2F::Scale(sc, sc) *
                     D2D1::Matrix3x2F::Translation(boxLeft, boxTop));
    const ColorF line = SetAlpha(Rgba(ink, 1.0f), 0.92f);
    const ColorF colour = line;
    StrokeRoundRect(rt, D2D1::RectF(8.0f, 1.8f, 16.0f, 8.6f), 3.2f, colour, stroke / sc);
    StrokeRoundRect(rt, D2D1::RectF(6.4f, 8.6f, 17.6f, 11.2f), 1.2f, colour, stroke / sc);
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(Gfx::D2D()->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
      sink->BeginFigure(D2D1::Point2F(9.2f, 11.2f), D2D1_FIGURE_BEGIN_HOLLOW);
      sink->AddLine(D2D1::Point2F(9.2f, 16.0f));
      sink->AddLine(D2D1::Point2F(12.0f, 21.8f));
      sink->AddLine(D2D1::Point2F(14.8f, 16.0f));
      sink->AddLine(D2D1::Point2F(14.8f, 11.2f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      D2D1_STROKE_STYLE_PROPERTIES props{};
      props.startCap = D2D1_CAP_STYLE_ROUND;
      props.endCap = D2D1_CAP_STYLE_ROUND;
      props.lineJoin = D2D1_LINE_JOIN_ROUND;
      ComPtr<ID2D1StrokeStyle> style;
      ComPtr<ID2D1SolidColorBrush> brush;
      if (SUCCEEDED(Gfx::D2D()->CreateStrokeStyle(props, nullptr, 0, &style)) &&
          SUCCEEDED(rt->CreateSolidColorBrush(
              D2D1::ColorF(colour.r, colour.g, colour.b, colour.a), &brush))) {
        rt->DrawGeometry(path.Get(), brush.Get(), stroke / sc, style.Get());
      }
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
  }

  // Preview circle: solid, no border.
  {
    const D2D1_RECT_F preview = D2D1::RectF(
        static_cast<float>(cpPreview_.left), static_cast<float>(cpPreview_.top),
        static_cast<float>(cpPreview_.right), static_cast<float>(cpPreview_.bottom));
    FillRoundRect(rt, preview, (preview.right - preview.left) / 2.0f, Rgba(rgb, 1.0f));
  }

  // Hue ring: 360 thin annular slices with anti-aliasing on, each overlapping its neighbour a
  // little so the sweep reads as one continuous band with smooth edges.
  {
    const float inner = cpInner_;
    const float outer = cpOuter_;
    DrawSoftGlow(rt, D2D1::RectF(cpCx_ - outer - 2.0f * s, cpCy_ - outer + 3.0f * s,
                                 cpCx_ + outer + 2.0f * s, cpCy_ + outer + 3.0f * s),
                 outer, 9.0f * s, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.5f), 5);
    const int slices = 360;
    for (int i = 0; i < slices; ++i) {
      const float a0 = (static_cast<float>(i) / slices) * 6.2831853f;
      const float a1 = (static_cast<float>(i + 1) / slices) * 6.2831853f + 0.012f;
      const float x0o = cpCx_ + std::sin(a0) * outer, y0o = cpCy_ - std::cos(a0) * outer;
      const float x1o = cpCx_ + std::sin(a1) * outer, y1o = cpCy_ - std::cos(a1) * outer;
      const float x0i = cpCx_ + std::sin(a0) * inner, y0i = cpCy_ - std::cos(a0) * inner;
      const float x1i = cpCx_ + std::sin(a1) * inner, y1i = cpCy_ - std::cos(a1) * inner;
      ComPtr<ID2D1PathGeometry> geo;
      ComPtr<ID2D1GeometrySink> sink;
      if (FAILED(Gfx::D2D()->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) continue;
      sink->BeginFigure(D2D1::Point2F(x0o, y0o), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(D2D1::Point2F(x1o, y1o));
      sink->AddLine(D2D1::Point2F(x1i, y1i));
      sink->AddLine(D2D1::Point2F(x0i, y0i));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      const unsigned slice = ColorFromHsv((static_cast<float>(i) + 0.5f) / slices, 1.0f, 1.0f);
      ComPtr<ID2D1SolidColorBrush> brush;
      if (SUCCEEDED(rt->CreateSolidColorBrush(
              D2D1::ColorF(static_cast<float>((slice >> 16) & 0xFF) / 255.0f,
                           static_cast<float>((slice >> 8) & 0xFF) / 255.0f,
                           static_cast<float>(slice & 0xFF) / 255.0f, 1.0f),
              &brush))) {
        rt->FillGeometry(geo.Get(), brush.Get());
      }
    }
    StrokeRoundRect(rt, D2D1::RectF(cpCx_ - outer, cpCy_ - outer, cpCx_ + outer, cpCy_ + outer),
                    outer, SetAlpha(Rgba(0xFFFFFF, 1.0f), 0.14f), 1.0f);
    StrokeRoundRect(rt, D2D1::RectF(cpCx_ - inner, cpCy_ - inner, cpCx_ + inner, cpCy_ + inner),
                    inner, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.55f), 1.5f * s);
  }

  // Saturation / brightness disc: pure hue, faded to white from the left and to black downwards,
  // clipped to the disc so its edge is a clean circle.
  {
    const float disc = cpDiscR_;
    DrawSoftGlow(rt, D2D1::RectF(cpCx_ - disc - 1.0f * s, cpCy_ - disc + 3.0f * s,
                                 cpCx_ + disc + 1.0f * s, cpCy_ + disc + 3.0f * s),
                 disc, 8.0f * s, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.5f), 4);
    ComPtr<ID2D1EllipseGeometry> ellipse;
    if (SUCCEEDED(Gfx::D2D()->CreateEllipseGeometry(
            D2D1::Ellipse(D2D1::Point2F(cpCx_, cpCy_), disc, disc), &ellipse))) {
      rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), ellipse.Get()), nullptr);
      FillRoundRect(rt, D2D1::RectF(cpCx_ - disc, cpCy_ - disc, cpCx_ + disc, cpCy_ + disc), disc,
                    Rgba(ColorFromHsv(cpHue_, 1.0f, 1.0f), 1.0f));
      ComPtr<ID2D1LinearGradientBrush> whiteToNone;
      D2D1_GRADIENT_STOP white[2] = {{0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
                                     {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}};
      ComPtr<ID2D1GradientStopCollection> whiteStops;
      if (SUCCEEDED(rt->CreateGradientStopCollection(white, 2, &whiteStops)) &&
          SUCCEEDED(rt->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(cpCx_ - disc, cpCy_),
                                                  D2D1::Point2F(cpCx_ + disc, cpCy_)),
              whiteStops.Get(), &whiteToNone))) {
        rt->FillRectangle(D2D1::RectF(cpCx_ - disc, cpCy_ - disc, cpCx_ + disc, cpCy_ + disc),
                          whiteToNone.Get());
      }
      ComPtr<ID2D1LinearGradientBrush> darkDown;
      D2D1_GRADIENT_STOP darkStops[2] = {{0.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)},
                                         {1.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f)}};
      ComPtr<ID2D1GradientStopCollection> darkCollection;
      if (SUCCEEDED(rt->CreateGradientStopCollection(darkStops, 2, &darkCollection)) &&
          SUCCEEDED(rt->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties(D2D1::Point2F(cpCx_, cpCy_ - disc),
                                                  D2D1::Point2F(cpCx_, cpCy_ + disc)),
              darkCollection.Get(), &darkDown))) {
        rt->FillRectangle(D2D1::RectF(cpCx_ - disc, cpCy_ - disc, cpCx_ + disc, cpCy_ + disc),
                          darkDown.Get());
      }
      rt->PopLayer();
    }
    // Rim: a dark inner edge and a faint light outer edge give the disc depth.
    StrokeRoundRect(rt, D2D1::RectF(cpCx_ - disc, cpCy_ - disc, cpCx_ + disc, cpCy_ + disc),
                    disc, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.45f), 2.0f * s);
    StrokeRoundRect(rt, D2D1::RectF(cpCx_ - disc - 1.5f * s, cpCy_ - disc - 1.5f * s,
                                    cpCx_ + disc + 1.5f * s, cpCy_ + disc + 1.5f * s),
                    disc + 1.5f * s, SetAlpha(Rgba(0xFFFFFF, 1.0f), 0.10f), 1.0f);
    // Marker on the surface.
    const float half = cpInscribed_;
    const float px = cpCx_ - half + cpSat_ * half * 2.0f;
    const float py = cpCy_ - half + (1.0f - cpVal_) * half * 2.0f;
    const float r = M(9);
    StrokeRoundRect(rt, D2D1::RectF(px - r, py - r, px + r, py + r), r, Rgba(0x000000, 0.5f),
                    1.0f * s);
    StrokeRoundRect(rt, D2D1::RectF(px - r + 2.0f * s, py - r + 2.0f * s, px + r - 2.0f * s,
                                    py + r - 2.0f * s),
                    r, Rgba(0xFFFFFF, 1.0f), 2.0f * s);
  }

  // Marker on the ring: a solid white dot.
  {
    const float midRadius = (cpOuter_ + cpInner_) / 2.0f;
    const float angle = cpHue_ * 6.2831853f;
    const float mx = cpCx_ + std::sin(angle) * midRadius;
    const float my = cpCy_ - std::cos(angle) * midRadius;
    const float r = (cpOuter_ - cpInner_) * 0.34f;
    FillRoundRect(rt, D2D1::RectF(mx - r, my - r, mx + r, my + r), r, Rgba(0xFFFFFF, 1.0f));
  }

  // "Hex" caption and value inside the disc, upper centre.
  {
    const float cx = cpCx_;
    const float labelY = cpCy_ - M(78);
    wchar_t hex[16]{};
    swprintf_s(hex, L"%02X%02X%02X", (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    const bool copied = cpCopiedAt_ != 0 && GetTickCount() - cpCopiedAt_ < 1400;
    const float boxW = cpDiscR_ * 0.88f;
    const float shadowDrop = 1.5f * s;
    // As in the reference sheet the code is always white; a soft dark shadow keeps it readable
    // even when the picked colour is a pale tint.
    auto labelWithShadow = [&](const std::wstring& text, float size, int weight, float y0,
                               float y1, float alpha) {
      DrawLabel(rt, text, TextFormat(size, weight, 1),
                D2D1::RectF(cx - boxW, y0 + shadowDrop, cx + boxW, y1 + shadowDrop),
                SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, 0.42f * alpha));
      DrawLabel(rt, text, TextFormat(size, weight, 1), D2D1::RectF(cx - boxW, y0, cx + boxW, y1),
                SetAlpha(Rgba(0xFFFFFF, 1.0f), alpha));
    };
    if (cpMode_ == 0) {
      labelWithShadow(L"Hex", 28.0f * U, 300, labelY - M(44), labelY + M(6), 0.82f);
      labelWithShadow(copied ? L"copied" : hex, 42.0f * U, 700, labelY, labelY + M(60), 0.98f);
    } else {
      labelWithShadow(L"Pantone", 28.0f * U, 300, labelY - M(44), labelY + M(6), 0.82f);
      labelWithShadow(L"\u2014", 42.0f * U, 700, labelY, labelY + M(60), 0.98f);
    }
  }

}

void SettingsWindow::PaintPickerFlyout(ID2D1RenderTarget* rt, float s) {
  if (openPicker_ < 0 || static_cast<size_t>(openPicker_) >= controls_.size()) return;
  if (controls_[static_cast<size_t>(openPicker_)].kind != Kind::Picker) return;
  const Control& control = controls_[static_cast<size_t>(openPicker_)];
  const ThemePalette& palette = Theme::Instance().Palette();

  // A colour picker is a grid, not a list: 12 hues x 4 shades plus a row of neutrals. Rendering 54
  // full-width rows was the wrong interaction model, and it is what made the flyout feel broken.
  const bool colourMode = !control.optionGlyphs.empty() && !control.optionGlyphs[0].empty() &&
                          control.optionGlyphs[0][0] == L'#';
  if (colourMode) {
    if (cpActive_) {
      controlRightForPicker_ = control.rect.right;
      controlBottomForPicker_ = control.rect.bottom + Scale(4, dpi_);
      cpLayout(controlRightForPicker_, controlBottomForPicker_);
      PaintColourPicker(rt, s);
      return;
    }
    const int pad = Scale(14, dpi_);
    // The panel may hang to the left of the dropdown: it is sized for the full twelve-hue grid,
    // not squeezed into the width of the value box.
    PaletteLayout layout = BuildPaletteLayout(static_cast<int>(control.options.size()),
                                              Scale(kContentLeft, dpi_),
                                              control.rect.bottom + Scale(4, dpi_),
                                              control.rect.right, textScale_, dpi_);
    RECT clientRect{};
    if (hwnd_ != nullptr) GetClientRect(hwnd_, &clientRect);
    if (layout.box.bottom > clientRect.bottom - Scale(8, dpi_)) {
      const int shift = layout.box.bottom - (clientRect.bottom - Scale(8, dpi_));
      layout.box.top -= shift;
      layout.box.bottom -= shift;
      for (RECT& cell : layout.cells) {
        cell.top -= shift;
        cell.bottom -= shift;
      }
      layout.strip.top -= shift;
      layout.strip.bottom -= shift;
    }
    pickerBox_ = layout.box;
    pickerItems_ = layout.cells;
    pickerStrip_ = layout.strip;

    const D2D1_RECT_F box = D2D1::RectF(static_cast<float>(pickerBox_.left),
                                        static_cast<float>(pickerBox_.top),
                                        static_cast<float>(pickerBox_.right),
                                        static_cast<float>(pickerBox_.bottom));
    FillRoundRect(rt, box, 10.0f * s, Rgba(palette.dark ? 0x27292F : 0xFFFFFF, 0.99f));
    StrokeRoundRect(rt, box, 10.0f * s, SetAlpha(Rgba(palette.border, 1.0f), 0.9f), 1.0f);

    const int current = static_cast<int>(std::lround(control.value));
    for (size_t i = 0; i < pickerItems_.size(); ++i) {
      if (i >= control.optionGlyphs.size()) break;
      const unsigned rgb = ColorFromHex(control.optionGlyphs[i]);
      const RECT& cell = pickerItems_[i];
      const D2D1_RECT_F chip = D2D1::RectF(static_cast<float>(cell.left),
                                           static_cast<float>(cell.top),
                                           static_cast<float>(cell.right),
                                           static_cast<float>(cell.bottom));
      const float chipRadius = (chip.right - chip.left) * 0.26f;
      FillRoundRect(rt, chip, chipRadius, Rgba(rgb, 1.0f));
      StrokeRoundRect(rt, chip, chipRadius, SetAlpha(Rgba(palette.border, 1.0f), 0.45f), 1.0f);
      if (static_cast<int>(i) == current) {
        // Two rings, tightened for the smaller chip: a light one hugging the swatch, then the accent.
        StrokeRoundRect(rt, D2D1::RectF(chip.left - 1.0f * s, chip.top - 1.0f * s,
                                        chip.right + 1.0f * s, chip.bottom + 1.0f * s),
                        chipRadius + 1.0f * s, SetAlpha(Rgba(palette.text, 1.0f), 0.55f), 1.0f);
        StrokeRoundRect(rt, D2D1::RectF(chip.left - 2.5f * s, chip.top - 2.5f * s,
                                        chip.right + 2.5f * s, chip.bottom + 2.5f * s),
                        chipRadius + 2.5f * s, SetAlpha(Rgba(palette.accent, 1.0f), 1.0f),
                        1.6f * s);
      }
      if (static_cast<int>(i) == pickerHover_) {
        PaintChipHover(rt, chip, Rgba(palette.text, 1.0f), s, palette.dark);
      }
    }
    // The spectrum: the strip on the right gives every colour that is not one of the chips.
    const float stripTop = static_cast<float>(pickerStrip_.top);
    const float stripBottom = static_cast<float>(pickerStrip_.bottom);
    const float stripLeft = static_cast<float>(pickerStrip_.left);
    const float stripRight = static_cast<float>(pickerStrip_.right);
    const int bands = 72;
    for (int i = 0; i < bands; ++i) {
      const float t0 = static_cast<float>(i) / bands;
      const float t1 = static_cast<float>(i + 1) / bands;
      const unsigned rgb = ColorFromHsv(t0, 0.78f, 0.82f);
      FillRoundRect(rt, D2D1::RectF(stripLeft, stripTop + (stripBottom - stripTop) * t0,
                                    stripRight, stripTop + (stripBottom - stripTop) * t1 + 1.0f),
                    0.0f, Rgba(rgb, 1.0f));
    }
    const float stripRadius = (stripRight - stripLeft) / 2.0f;
    StrokeRoundRect(rt, D2D1::RectF(stripLeft, stripTop, stripRight, stripBottom), stripRadius,
                    SetAlpha(Rgba(palette.border, 1.0f), 0.7f), 1.0f);
    // A marker at the hue of the current colour, so the strip reports where the value sits.
    if (current >= 0 && static_cast<size_t>(current) < control.options.size()) {
      const float hue = HueFromRgb(ColorFromHex(control.optionGlyphs[static_cast<size_t>(current)]));
      const float markerY = stripTop + (stripBottom - stripTop) * hue;
      StrokeRoundRect(rt,
                      D2D1::RectF(stripLeft - 2.0f * s, markerY - 2.5f * s, stripRight + 2.0f * s,
                                  markerY + 2.5f * s),
                      2.5f * s, SetAlpha(Rgba(palette.text, 1.0f), 0.9f), 1.6f * s);
    }
    return;
  }
  // The flyout hangs under the value box, as tall as the window allows, and scrolls by wheel.
  const int rowHeight = Scale(30, dpi_);
  RECT clientRect{};
  if (hwnd_ != nullptr) GetClientRect(hwnd_, &clientRect);
  const int clientHeight = clientRect.bottom;
  const int maxRows = std::max(3, (clientHeight - Scale(80, dpi_)) / rowHeight);
  const int total = static_cast<int>(control.options.size());
  const int visible = std::min<int>(total, maxRows);
  if (pickerScroll_ > total - visible) pickerScroll_ = std::max(0, total - visible);
  if (pickerScroll_ < 0) pickerScroll_ = 0;
  const int width = std::max<int>(Scale(240, dpi_), control.rect.right - control.rect.left);
  pickerBox_ = RECT{control.rect.right - width, control.rect.bottom + Scale(4, dpi_),
                    control.rect.right, control.rect.bottom + Scale(4, dpi_) + visible * rowHeight +
                                                               Scale(8, dpi_)};
  if (pickerBox_.bottom > clientHeight - Scale(8, dpi_)) {
    const int shift = pickerBox_.bottom - (clientHeight - Scale(8, dpi_));
    pickerBox_.top -= shift;
    pickerBox_.bottom -= shift;
  }
  const D2D1_RECT_F box = D2D1::RectF(static_cast<float>(pickerBox_.left),
                                      static_cast<float>(pickerBox_.top),
                                      static_cast<float>(pickerBox_.right),
                                      static_cast<float>(pickerBox_.bottom));
  FillRoundRect(rt, box, 10.0f * s, Rgba(palette.dark ? 0x23242A : 0xFFFFFF, 0.99f));
  StrokeRoundRect(rt, box, 10.0f * s, SetAlpha(Rgba(palette.border, 1.0f), 0.9f), 1.0f);

  pickerItems_.clear();
  for (int row = 0; row < visible; ++row) {
    const size_t option = static_cast<size_t>(pickerScroll_) + static_cast<size_t>(row);
    if (option >= control.options.size()) break;
    const RECT item{pickerBox_.left + Scale(6, dpi_), pickerBox_.top + Scale(4, dpi_) + row * rowHeight,
                    pickerBox_.right - Scale(6, dpi_),
                    pickerBox_.top + Scale(4, dpi_) + (row + 1) * rowHeight};
    pickerItems_.push_back(item);
    const D2D1_RECT_F itemBox = D2D1::RectF(static_cast<float>(item.left),
                                            static_cast<float>(item.top),
                                            static_cast<float>(item.right),
                                            static_cast<float>(item.bottom));
    const bool chosen = static_cast<int>(option) == static_cast<int>(std::lround(control.value));
    if (chosen || row == pickerHover_) {
      FillRoundRect(rt, itemBox, 7.0f * s,
                    SetAlpha(Rgba(palette.accent, 1.0f), chosen ? 0.24f : 0.12f));
    }
    // Colour options carry their hex in optionGlyphs: draw a swatch instead of a line of text.
    if (!control.optionGlyphs.empty() && option < control.optionGlyphs.size() &&
        !control.optionGlyphs[option].empty() && control.optionGlyphs[option][0] == L'#') {
      const unsigned rgb = ColorFromHex(control.optionGlyphs[option]);
      const float size = (itemBox.bottom - itemBox.top) - 8.0f * s;
      const D2D1_RECT_F swatch = D2D1::RectF(itemBox.left + 8.0f * s,
                                             (itemBox.top + itemBox.bottom) / 2.0f - size / 2.0f,
                                             itemBox.left + 8.0f * s + size,
                                             (itemBox.top + itemBox.bottom) / 2.0f + size / 2.0f);
      FillRoundRect(rt, swatch, 5.0f * s, Rgba(rgb, 1.0f));
      StrokeRoundRect(rt, swatch, 5.0f * s, SetAlpha(Rgba(palette.border, 1.0f), 0.9f), 1.0f);
      DrawLabel(rt, control.options[option], TextFormat(11.5f * s, 500, 0),
                D2D1::RectF(swatch.right + 10.0f * s, itemBox.top, itemBox.right - 6.0f * s,
                            itemBox.bottom),
                SetAlpha(Rgba(palette.text, 1.0f), chosen ? 1.0f : 0.85f));
      continue;
    }
    // Fonts are drawn in their own face, so the list is a preview as well as a chooser.
    IDWriteTextFormat* format = TextFormat(12.0f * s, chosen ? 600 : 500, 0);
    if (openPicker_ >= 0 && !control.optionGlyphs.empty() &&
        option < control.optionGlyphs.size() && !control.optionGlyphs[option].empty()) {
      format = Gfx::FormatFamily(control.optionGlyphs[option].c_str(), 12.0f * s,
                                 chosen ? 600 : 500, 0);
    }
    DrawLabel(rt, control.options[option], format,
              D2D1::RectF(itemBox.left + 8.0f * s, itemBox.top, itemBox.right - 6.0f * s,
                          itemBox.bottom),
              SetAlpha(Rgba(palette.text, 1.0f), chosen ? 1.0f : 0.9f));
  }
}

void SettingsWindow::SelectPickerOption(int controlIndex, double value) {
  if (controlIndex < 0 || static_cast<size_t>(controlIndex) >= controls_.size()) return;
  Control& control = controls_[static_cast<size_t>(controlIndex)];
  if (control.kind != Kind::Picker) return;
  if (value < 0 || value >= static_cast<double>(control.options.size())) return;
  // An action entry ("Custom font...") must run every time it is clicked, even when the row already
  // shows it: choosing it is an action, not a state change.
  const bool isAction = static_cast<int>(std::lround(value)) == control.actionIndex;

  const int keepScroll = scroll_;
  const std::function<void(double)> setter = control.onSet;   // copy: the setter may outlive control
  if (isAction) {
    // "Custom font..." is an action: it must run even when the row already shows it.
    control.value = value;
    if (setter) setter(value);
    scroll_ = keepScroll;
    Commit();
    Layout();
    Repaint();
    return;
  }
  control.value = value;
  if (logger_ != nullptr) {
    logger_(L"Picker: \"" + control.label + L"\" -> " + control.options[static_cast<size_t>(value)] +
            L" (option " + std::to_wstring(static_cast<int>(std::lround(value))) + L").");
  }
  openPicker_ = -1;
  pickerItems_.clear();
  pickerHover_ = -1;
  if (setter) setter(value);
  scroll_ = keepScroll;   // a selection must not jump the page back to the top
  // Commit can rebuild nothing here, but it does notify the app, which repaints; one call, one frame.
  Commit();
  Layout();
  Repaint();
}

void SettingsWindow::DebugOpenPicker(int which) {
  int seen = 0;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind != Kind::Picker) continue;
    if (seen++ != which) continue;
    OpenColourPicker(static_cast<int>(i));
    pickerHover_ = 1;
    Layout();
    Repaint();
    if (hwnd_ != nullptr) UpdateWindow(hwnd_);   // force the frame now, so the capture sees it
    return;
  }
}

void SettingsWindow::DebugCycleControls(int rounds) {
  DebugCyclePickers(rounds);
  for (int round = 0; round < rounds; ++round) {
    for (size_t index = 0; index < controls_.size(); ++index) {
      if (controls_[index].kind != Kind::Stepper && controls_[index].kind != Kind::Segment) continue;
      const Control snapshot = controls_[index];   // the setter may rebuild the page
      const double next = controls_[index].kind == Kind::Segment
                              ? std::fmod(snapshot.value + 1, std::max(1.0, static_cast<double>(
                                                                                 snapshot.options.size())))
                              : std::min(snapshot.maxValue, snapshot.value + snapshot.step);
      const std::function<void(double)> setter = snapshot.onSet;
      if (!setter) continue;
      setter(next);
      Commit();
      MSG message{};
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
    }
  }
}

void SettingsWindow::DebugChooseFirstPicker(int value, const wchar_t* labelFilter) {
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind != Kind::Picker) continue;
    if (labelFilter != nullptr && controls_[i].label.find(labelFilter) == std::wstring::npos) {
      continue;
    }
    SelectPickerOption(static_cast<int>(i), static_cast<double>(value));
    return;
  }
}

std::wstring SettingsWindow::DebugBeadColourRow() {
  // Drives the bead-colour row the way a mouse does: a press on the row opens the sheet, then a
  // press on one of its swatches, so both handlers run for real.
  auto ClickClient = [this](POINT pt) {
    const LPARAM at = MAKELPARAM(pt.x, pt.y);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, at);
  };
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].label != L"Bead colour") continue;
    const RECT row = controls_[i].rect;
    ClickClient(POINT{(row.left + row.right) / 2, (row.top + row.bottom) / 2});
    if (openPicker_ < 0) return L"bead row: the colour sheet did not open";
    if (cpRecentRects_.empty()) return L"bead row: sheet has no swatches";
    const size_t pick = cpRecentRects_.size() > 4 ? 4 : 0;
    const RECT swatch = cpRecentRects_[pick];
    ClickClient(POINT{(swatch.left + swatch.right) / 2, (swatch.top + swatch.bottom) / 2});
    wchar_t hex[16]{};
    swprintf_s(hex, L"#%06X", draft_.pagerColour & 0xFFFFFF);
    return std::wstring(L"bead row: sheet opened at ") + std::to_wstring(cpPanel_.left) + L"," +
           std::to_wstring(cpPanel_.top) + L", swatch " + std::to_wstring(pick) +
           L" picked, draft colour " + hex;
  }
  return L"bead row: not found on this page";
}

bool SettingsWindow::DebugLivePick(unsigned rgb, const wchar_t* labelFilter) {
  for (size_t i = 0; i < controls_.size(); ++i) {
    Control& control = controls_[i];
    if (control.kind != Kind::Picker || !control.onColorPicked) continue;
    if (labelFilter != nullptr && control.label.find(labelFilter) == std::wstring::npos) continue;
    openPicker_ = static_cast<int>(i);
    pickerScroll_ = 0;
    cpInit(control.colourValue);
    cpApply_ = control.onColorPicked;
    controlRightForPicker_ = control.rect.right;
    controlBottomForPicker_ = control.rect.bottom + Scale(4, dpi_);
    cpLayout(controlRightForPicker_, controlBottomForPicker_);
    for (int s = 0; s < cpRecentCount_ && s < static_cast<int>(cpRecentRects_.size()); ++s) {
      if (cpRecent_[s] != (rgb & 0xFFFFFF)) continue;
      const RECT swatch = cpRecentRects_[static_cast<size_t>(s)];
      const LPARAM where = MAKELPARAM((swatch.left + swatch.right) / 2, (swatch.top + swatch.bottom) / 2);
      SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, where);
      SendMessageW(hwnd_, WM_LBUTTONUP, 0, where);
      return openPicker_ >= 0;
    }
    return false;
  }
  return false;
}

void SettingsWindow::DebugSelectFontOption(int option) {
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::Picker && controls_[i].hasAddButton) {
      SelectPickerOption(static_cast<int>(i), static_cast<double>(option));
      return;
    }
  }
}

bool SettingsWindow::DebugClickSegment(const std::wstring& label, int option) {
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind != Kind::Segment || controls_[i].label != label) continue;
    const std::function<void(double)> setter = controls_[i].onSet;
    if (!setter) return false;
    setter(static_cast<double>(option));
    SendMessageW(hwnd_, kRebuildLater, 0, 0);   // the same handler the posted rebuild runs
    return true;
  }
  return false;
}

std::wstring SettingsWindow::DebugChipReport() const {
  std::wstring text;
  for (int i = 0; i < 4; ++i) {
    text += L"[" + std::to_wstring(i) + L" " + std::to_wstring(chipFrom_[i].left) + L"," +
            std::to_wstring(chipFrom_[i].top) + L"->" + std::to_wstring(chipTo_[i].left) + L"," +
            std::to_wstring(chipTo_[i].top) + L"] ";
  }
  return text;
}

void SettingsWindow::DebugSwapChips(int a, int b) {
  // The exact path a drop takes, so the animation can be inspected without dragging.
  static const wchar_t* kNames[] = {L"Add", L"Refresh", L"Settings", L"Exit"};
  std::vector<std::wstring> tokens;
  size_t start = 0;
  while (start <= draft_.launcherActionsOrder.size()) {
    const size_t comma = draft_.launcherActionsOrder.find(L',', start);
    tokens.push_back(draft_.launcherActionsOrder.substr(
        start, comma == std::wstring::npos ? std::wstring::npos : comma - start));
    if (comma == std::wstring::npos) break;
    start = comma + 1;
  }
  while (tokens.size() < 4) tokens.push_back(kNames[tokens.size()]);
  if (a < 0 || b < 0 || a >= 4 || b >= 4) return;
  {
    const std::wstring moved = tokens[static_cast<size_t>(a)];
    tokens.erase(tokens.begin() + a);
    tokens.insert(tokens.begin() + b, moved);
  }
  std::wstring text;
  for (size_t i = 0; i < 4; ++i) {
    if (i > 0) text += L",";
    text += tokens[i];
  }
  RECT before[4]{};
  for (int i = 0; i < 4; ++i) before[i] = chipRects_[i];
  draft_.launcherActionsOrder = text;
  if (callbacks_.onSettingsChanged) callbacks_.onSettingsChanged(draft_);
  Layout();
  auto sourceSlot = [a, b](int newIndex) {
    if (b > a) {
      if (newIndex == b) return a;
      if (newIndex >= a && newIndex < b) return newIndex + 1;
    } else if (b < a) {
      if (newIndex == b) return a;
      if (newIndex > b && newIndex <= a) return newIndex - 1;
    }
    return newIndex;
  };
  for (int i = 0; i < 4; ++i) {
    chipTo_[i] = chipRects_[i];
    chipFrom_[i] = before[sourceSlot(i)];
  }
  chipAnimStart_ = GetTickCount();
  chipAnimating_ = true;
  SetTimer(hwnd_, kChipTimerId, 15, nullptr);
  Repaint();
}

void SettingsWindow::DebugClickAddButton() {
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (!controls_[i].hasAddButton) continue;
    const RECT& add = controls_[i].addRect;
    const LPARAM point = MAKELPARAM((add.left + add.right) / 2, (add.top + add.bottom) / 2);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
    return;
  }
}

bool SettingsWindow::DebugPickPager(int index) {
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind != Kind::PagerCard) continue;
    if (index < 0 || index >= static_cast<int>(controls_[i].optionRects.size())) return false;
    const RECT& cell = controls_[i].optionRects[static_cast<size_t>(index)];
    const LPARAM point = MAKELPARAM((cell.left + cell.right) / 2, (cell.top + cell.bottom) / 2);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
    // The click must have landed on the settings themselves, not just on the pixels.
    return draft_.pagerStyle == PagerStyleAt(index).id;
  }
  return false;
}

std::wstring SettingsWindow::DebugClickEntryBadge(int row) {
  SetPage(6);
  Layout();
  int index = -1;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::AppList && row < static_cast<int>(controls_[i].pages.size())) {
      index = static_cast<int>(i);
      break;
    }
  }
  if (index < 0) return L"no Applications list with that row";
  const Control& control = controls_[static_cast<size_t>(index)];
  const int before = control.pages[static_cast<size_t>(row)];
  const RECT badge = EntryPageBadgeRect(control, row);
  const LPARAM point = MAKELPARAM((badge.left + badge.right) / 2, (badge.top + badge.bottom) / 2);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
  // The list is rebuilt by the callback, so look the row up again instead of trusting the old copy.
  int after = before;
  for (const Control& next : controls_) {
    if (next.kind == Kind::AppList && row < static_cast<int>(next.pages.size())) {
      after = next.pages[static_cast<size_t>(row)];
      break;
    }
  }
  std::wstringstream out;
  out << L"row " << row << L": screen " << (before + 1) << L" -> " << (after + 1);
  return out.str();
}

std::wstring SettingsWindow::DebugScreenOp(const std::wstring& op) {
  if (hwnd_ == nullptr) return L"no window";
  SetPage(6);
  Layout();
  const auto screenControl = [this]() -> const Control* {
    for (const Control& c : controls_) {
      if (c.kind == Kind::ScreenList) return &c;
    }
    return nullptr;
  };
  const size_t colon = op.find(L':');
  const std::wstring verb = op.substr(0, colon);
  const int arg = colon == std::wstring::npos ? 0 : _wtoi(op.substr(colon + 1).c_str());
  std::wstringstream out;
  if (verb == L"add") {
    bool clicked = false;
    for (const Control& c : controls_) {
      if (c.kind == Kind::Button && c.label.find(L"screen") != std::wstring::npos) {
        const LPARAM lp = MAKELPARAM((c.rect.left + c.rect.right) / 2,
                                     (c.rect.top + c.rect.bottom) / 2);
        SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, lp);
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, lp);
        clicked = true;
        break;
      }
    }
    out << (clicked ? L"clicked Add screen" : L"no Add screen button");
  } else if (verb == L"move") {
    // Press the row in hand, travel to the target slot and release - the gesture, not the result.
    const Control* c = screenControl();
    if (c == nullptr || c->rowHeight <= 0) return L"no screen list";
    const int rows = static_cast<int>(c->options.size());
    const size_t comma = op.find(L',');
    const int from = _wtoi(op.substr(colon + 1).c_str());
    const int to = comma == std::wstring::npos ? -1 : _wtoi(op.substr(comma + 1).c_str());
    if (from < 0 || to < 0 || from >= rows || to >= rows) return L"no such screen";
    const int x = c->list.left + Scale(40, dpi_);
    const auto rowY = [&](int row) {
      return c->list.top + row * c->rowHeight + c->rowHeight / 2;
    };
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, rowY(from)));
    const int steps = std::max(1, std::abs(to - from) * 4);
    for (int i = 1; i <= steps; ++i) {
      const int y = rowY(from) + (rowY(to) - rowY(from)) * i / steps;
      SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y));
    }
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(x, rowY(to)));
    out << L"dragged screen " << (from + 1) << L" to slot " << (to + 1);
  } else if (verb == L"sel" || verb == L"rem") {
    const Control* c = screenControl();
    if (c == nullptr || arg < 0 || arg >= static_cast<int>(c->options.size())) {
      return L"no such screen";
    }
    POINT pt{0, 0};
    if (verb == L"rem") {
      if (arg >= static_cast<int>(c->minusRects.size()) ||
          c->minusRects[static_cast<size_t>(arg)].right <=
              c->minusRects[static_cast<size_t>(arg)].left) {
        return L"that screen has no minus";
      }
      const RECT& minus = c->minusRects[static_cast<size_t>(arg)];
      pt = POINT{(minus.left + minus.right) / 2, (minus.top + minus.bottom) / 2};
    } else {
      pt = POINT{c->list.left + Scale(40, dpi_), c->list.top + arg * c->rowHeight + c->rowHeight / 2};
    }
    const LPARAM lp = MAKELPARAM(pt.x, pt.y);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, lp);
    out << (verb == L"rem" ? L"clicked minus of screen " : L"clicked screen ") << (arg + 1);
  } else {
    return L"unknown op " + op;
  }
  const Control* after = screenControl();
  out << L"; screens " << (after != nullptr ? after->options.size() : size_t{0}) << L", managing "
      << (addToPage_ + 1) << L", lists";
  if (after != nullptr) {
    for (size_t i = 0; i < after->options.size(); ++i) {
      out << L" " << after->options[i] << L"="
          << (i < after->pages.size() ? after->pages[i] : -1);
    }
  }
  return out.str();
}

std::wstring SettingsWindow::DebugAppDrag(int from, int to, bool hold) {
  if (hwnd_ == nullptr) return L"no window";
  SetPage(6);
  Layout();
  const Control* list = nullptr;
  for (const Control& c : controls_) {
    if (c.kind == Kind::AppList) {
      list = &c;
      break;
    }
  }
  if (list == nullptr || list->rowHeight <= 0) return L"no app list";
  const int rows = static_cast<int>(list->options.size());
  if (from < 0 || to < 0 || from >= rows || to >= rows) return L"no such row";
  const int x = list->list.left + Scale(60, dpi_);
  const auto rowY = [&](int row) { return list->list.top + row * list->rowHeight + list->rowHeight / 2; };
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(x, rowY(from)));
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, rowY(from)));
  const int steps = std::max(1, std::abs(to - from) * 4);
  for (int i = 1; i <= steps; ++i) {
    const int y = rowY(from) + (rowY(to) - rowY(from)) * i / steps;
    SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y));
  }
  if (hold) {
    // Leave the row in hand for a snapshot. Pump the timer so the step-aside ease settles first,
    // otherwise the frame shows the rows a tick before they start moving.
    MSG pump{};
    const DWORD until = GetTickCount() + 140;
    while (GetTickCount() < until) {
      while (PeekMessageW(&pump, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&pump);
        DispatchMessageW(&pump);
      }
      Sleep(8);
    }
    UpdateWindow(hwnd_);
    return L"holding row " + std::to_wstring(from + 1) + L" over slot " + std::to_wstring(to + 1);
  }
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(x, rowY(to)));
  MSG msg{};
  for (int guard = 0; guard < 64 && PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE); ++guard) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  std::wstring order;
  for (const Control& c : controls_) {
    if (c.kind != Kind::AppList) continue;
    for (size_t i = 0; i < c.options.size(); ++i) {
      if (!order.empty()) order += L", ";
      order += c.options[i];
    }
  }
  return L"dragged app row " + std::to_wstring(from + 1) + L" to slot " + std::to_wstring(to + 1) +
         L"; list now [" + order + L"]";
}

std::wstring SettingsWindow::DebugPlacementToggle() {
  SetPage(7);
  Layout();
  int index = -1;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::Toggle && controls_[i].label == L"Beads under the buttons") {
      index = static_cast<int>(i);
    }
  }
  std::wstringstream report;
  if (index < 0) {
    report << L"placement toggle missing";
    return report.str();
  }
  const Control& control = controls_[static_cast<size_t>(index)];
  report << L"placement toggle at " << control.rect.left << L"," << control.rect.top << L" to "
         << control.rect.right << L"," << control.rect.bottom << L", before "
         << (draft_.pagerAtBottom ? L"below" : L"above");
  const LPARAM point = MAKELPARAM(control.rect.right - Scale(26, dpi_),
                                  (control.rect.top + control.rect.bottom) / 2);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
  report << L", after " << (draft_.pagerAtBottom ? L"below" : L"above");
  return report.str();
}

std::wstring SettingsWindow::DebugScreenRows(int pages, bool keepLast) {
  SetPage(7);
  Layout();
  int sliderIndex = -1;
  int toggleIndex = -1;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::Slider && controls_[i].label == L"Screens") {
      sliderIndex = static_cast<int>(i);
    }
    if (controls_[i].kind == Kind::Toggle && controls_[i].label == L"Reopen on the last screen") {
      toggleIndex = static_cast<int>(i);
    }
  }
  std::wstringstream report;
  report << (sliderIndex >= 0 ? L"slider found" : L"slider missing") << L", "
         << (toggleIndex >= 0 ? L"toggle found" : L"toggle missing");
  if (sliderIndex >= 0) {
    const Control& control = controls_[static_cast<size_t>(sliderIndex)];
    // The same mapping the drag uses, so the click lands on the value a user would get there.
    const int trackLeft = control.rect.left;
    const int trackRight = control.rect.right - Scale(52, dpi_);
    const int wanted = std::clamp(pages, 1, 9);
    const double fraction = static_cast<double>(wanted - 1) / 8.0;
    const int x = trackLeft + static_cast<int>(std::lround(fraction * (trackRight - trackLeft)));
    const LPARAM point = MAKELPARAM(x, (control.rect.top + control.rect.bottom) / 2);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
    report << L", clicked for " << wanted << L" -> " << draft_.launcherPageCount;
  }
  if (toggleIndex >= 0) {
    const Control& control = controls_[static_cast<size_t>(toggleIndex)];
    if (draft_.keepLastPage != keepLast) {
      const LPARAM point = MAKELPARAM((control.card.left + control.card.right) / 2,
                                      (control.card.top + control.card.bottom) / 2);
      SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
      SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
      report << L", toggle -> " << (draft_.keepLastPage ? L"on" : L"off");
    } else {
      report << L", toggle already " << (keepLast ? L"on" : L"off");
    }
  }
  Commit();
  return report.str();
}

void SettingsWindow::DebugCyclePickers(int rounds) {
  std::vector<int> pickers;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::Picker) pickers.push_back(static_cast<int>(i));
  }
  for (int round = 0; round < rounds; ++round) {
    for (int index : pickers) {
      if (static_cast<size_t>(index) >= controls_.size()) continue;
      const int count = static_cast<int>(controls_[static_cast<size_t>(index)].options.size());
      if (count == 0) continue;
      int next = static_cast<int>(std::lround(controls_[static_cast<size_t>(index)].value)) + 1;
      if (next >= count) next = 0;
      openPicker_ = index;
      pickerScroll_ = 0;
      pickerHover_ = -1;
      SelectPickerOption(index, static_cast<double>(next));
      // Let the paint messages through, so each selection is followed by a real frame.
      MSG message{};
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
    }
  }
}

int SettingsWindow::ChipAt(POINT client, int* controlIndex) const {
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind != Kind::CommandBar) continue;
    for (int chip = 0; chip < 4; ++chip) {
      if (PtInRect(&chipRects_[chip], client)) {
        if (controlIndex != nullptr) *controlIndex = static_cast<int>(i);
        return chip;
      }
    }
  }
  return -1;
}

void SettingsWindow::RefreshChipShiftTargets() {
  for (int i = 0; i < 4; ++i) chipShiftGoal_[i] = 0.0f;
  if (chipDrag_ < 0 || chipDragTarget_ < 0) return;
  const int from = chipDrag_;
  const int target = chipDragTarget_;
  if (target > from) {
    for (int i = from + 1; i <= target; ++i) chipShiftGoal_[i] = -1.0f;
  } else if (target < from) {
    for (int i = target; i < from; ++i) chipShiftGoal_[i] = 1.0f;
  }
}

void SettingsWindow::ChipDrawRect(int index, RECT* out) const {
  if (index < 0 || index >= 4) return;
  if (!chipAnimating_) {
    *out = chipRects_[index];
    if (chipDrag_ >= 0) {
      // Held: the chip follows the pointer.
      if (index == chipDrag_) {
        out->left += chipDragDelta_.x;
        out->right += chipDragDelta_.x;
        out->top += chipDragDelta_.y;
        out->bottom += chipDragDelta_.y;
        return;
      }
      // The others slide aside while it hovers over them, exactly like the rows in the shutter:
      // the eased offset is what makes the gap open smoothly instead of jumping.
      const int pitch = chipRects_[1].left - chipRects_[0].left;
      const int shifted = static_cast<int>(std::lround(static_cast<float>(pitch) * chipShift_[index]));
      out->left += shifted;
      out->right += shifted;
    }
    return;
  }
  const DWORD elapsed = GetTickCount() - chipAnimStart_;
  const float duration = static_cast<float>(std::max(60, chipAnimMs_));
  const float t = std::clamp(static_cast<float>(elapsed) / duration, 0.0f, 1.0f);
  const float eased = t * t * (3.0f - 2.0f * t);   // smoothstep, so it settles instead of stopping
  const RECT& from = chipFrom_[index];
  const RECT& to = chipTo_[index];
  auto blend = [&](int a, int b) {
    return static_cast<LONG>(std::lround(static_cast<float>(a) +
                                        (static_cast<float>(b) - static_cast<float>(a)) * eased));
  };
  out->left = blend(from.left, to.left);
  out->top = blend(from.top, to.top);
  out->right = blend(from.right, to.right);
  out->bottom = blend(from.bottom, to.bottom);
}

bool SettingsWindow::HandleChipMouse(UINT message, LPARAM lParam) {
  const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
  const int chip = ChipAt(pt, nullptr);
  if (message == WM_LBUTTONDOWN) {
    if (chip < 0) return false;
    chipDrag_ = chip;
    chipDragTarget_ = chip;
    chipDragOrigin_ = pt;
    chipDragDelta_ = POINT{0, 0};
    RefreshChipShiftTargets();
    SetTimer(hwnd_, kChipTimerId, 15, nullptr);   // runs the step-aside easing too
    SetCapture(hwnd_);
    Repaint();
    return true;
  }
  if (message == WM_MOUSEMOVE) {
    bool dirty = false;
    if (chip != chipHover_) {
      chipHover_ = chip;
      dirty = true;
    }
    if (chipDrag_ >= 0) {
      // Horizontal only: the card slides left and right along the bar and never leaves its row,
      // however far up or down the pointer wanders.
      const int dx = pt.x - chipDragOrigin_.x;
      if (dx != chipDragDelta_.x) {
        chipDragDelta_ = POINT{dx, 0};
        dirty = true;
      }
      // The landing slot comes from the pointer's x against the slot centres, so a purely sideways
      // drag is all it takes to pick a target.
      int slot = -1;
      int bestDistance = 0;
      for (int i = 0; i < 4; ++i) {
        const int centre = (chipRects_[i].left + chipRects_[i].right) / 2;
        const int distance = std::abs(pt.x - centre);
        if (slot < 0 || distance < bestDistance) {
          bestDistance = distance;
          slot = i;
        }
      }
      if (slot >= 0 && slot != chipDragTarget_) {
        chipDragTarget_ = slot;
        RefreshChipShiftTargets();
        dirty = true;
      }
    }
    if (dirty) Repaint();
    return chipDrag_ >= 0;
  }
  if (message == WM_LBUTTONUP) {
    if (chipDrag_ < 0) return false;
    const int from = chipDrag_;
    const int target = chipDragTarget_ >= 0 ? chipDragTarget_ : from;
    // Where every chip is drawn right now, before the order changes: the slide starts from there.
    RECT visual[4]{};
    for (int i = 0; i < 4; ++i) ChipDrawRect(i, &visual[i]);
    chipDrag_ = -1;
    chipDragTarget_ = -1;
    chipDragDelta_ = POINT{0, 0};
    for (int i = 0; i < 4; ++i) {
      chipShift_[i] = 0.0f;
      chipShiftGoal_[i] = 0.0f;
    }
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (target != from) {
      // Move the token: pull it out of |from| and insert it at |target|, like the shutter's rows.
      static const wchar_t* kNames[] = {L"Add", L"Refresh", L"Settings", L"Exit"};
      std::vector<std::wstring> tokens;
      size_t start = 0;
      while (start <= draft_.launcherActionsOrder.size()) {
        const size_t comma = draft_.launcherActionsOrder.find(L',', start);
        tokens.push_back(draft_.launcherActionsOrder.substr(
            start, comma == std::wstring::npos ? std::wstring::npos : comma - start));
        if (comma == std::wstring::npos) break;
        start = comma + 1;
      }
      while (tokens.size() < 4) tokens.push_back(kNames[tokens.size()]);
      const std::wstring moved = tokens[static_cast<size_t>(from)];
      tokens.erase(tokens.begin() + from);
      tokens.insert(tokens.begin() + target, moved);
      std::wstring text;
      for (size_t i = 0; i < 4; ++i) {
        if (i > 0) text += L",";
        text += tokens[i];
      }
      draft_.launcherActionsOrder = text;
      if (callbacks_.onSettingsChanged) callbacks_.onSettingsChanged(draft_);
      Layout();
      // Each new slot starts from where that content was drawn a moment ago, then slides home.
      auto sourceSlot = [from, target](int newIndex) {
        if (target > from) {
          if (newIndex == target) return from;
          if (newIndex >= from && newIndex < target) return newIndex + 1;
        } else if (target < from) {
          if (newIndex == target) return from;
          if (newIndex > target && newIndex <= from) return newIndex - 1;
        }
        return newIndex;
      };
      for (int i = 0; i < 4; ++i) {
        chipTo_[i] = chipRects_[i];
        chipFrom_[i] = visual[sourceSlot(i)];
      }
      chipAnimStart_ = GetTickCount();
      chipAnimating_ = true;
      SetTimer(hwnd_, kChipTimerId, 15, nullptr);
    }
    Repaint();
    return true;
  }
  return false;
}

int SettingsWindow::ListRowAt(POINT client, int* controlIndex) const {
  for (size_t i = 0; i < controls_.size(); ++i) {
    const Control& control = controls_[i];
    if (control.kind != Kind::AppList) continue;
    if (client.x < control.list.left || client.x > control.list.right) continue;
    if (client.y < control.list.top || client.y >= control.list.bottom) continue;
    if (control.rowHeight <= 0) return -1;
    const int row = (client.y - control.list.top) / control.rowHeight;
    if (row < 0 || row >= static_cast<int>(control.options.size())) return -1;
    if (controlIndex != nullptr) *controlIndex = static_cast<int>(i);
    return row;
  }
  return -1;
}

int SettingsWindow::ScreenRowAt(POINT client, int* controlIndex) const {
  for (size_t i = 0; i < controls_.size(); ++i) {
    const Control& control = controls_[i];
    if (control.kind != Kind::ScreenList) continue;
    if (client.x < control.list.left || client.x > control.list.right) continue;
    if (client.y < control.list.top || client.y >= control.list.bottom) continue;
    if (control.rowHeight <= 0) return -1;
    const int row = (client.y - control.list.top) / control.rowHeight;
    if (row < 0 || row >= static_cast<int>(control.options.size())) return -1;
    if (controlIndex != nullptr) *controlIndex = static_cast<int>(i);
    return row;
  }
  return -1;
}

int SettingsWindow::EntryIndexAt(const Control& control, int row) const {
  if (row < 0 || row >= static_cast<int>(control.rowToEntry.size())) return row;
  return control.rowToEntry[static_cast<size_t>(row)];
}

RECT SettingsWindow::EntryPageBadgeRect(const Control& control, int row) const {
  const int rowTop = control.list.top + row * control.rowHeight;
  const int height = Scale(19, dpi_);
  const int width = Scale(30, dpi_);
  RECT badge{};
  badge.right = control.list.right - Scale(38, dpi_);   // just clear of the remove cross
  badge.left = badge.right - width;
  badge.top = rowTop + (control.rowHeight - height) / 2;
  badge.bottom = badge.top + height;
  return badge;
}

void SettingsWindow::CancelDrags() {
  const bool wasDragging =
      dragRowPending_ || dragRow_ >= 0 || chipDrag_ >= 0 || screenDragPending_;
  if (!wasDragging) return;
  dragRowPending_ = false;
  dragRow_ = -1;
  dragRowTarget_ = -1;
  dragRowDelta_ = 0;
  appShift_.assign(appShift_.size(), 0.0f);
  appShiftGoal_.assign(appShiftGoal_.size(), 0.0f);
  screenDragPending_ = false;
  screenDragActive_ = false;
  screenDrag_ = -1;
  screenDragTarget_ = -1;
  screenDragDelta_ = 0;
  screenShift_.assign(screenShift_.size(), 0.0f);
  screenShiftGoal_.assign(screenShiftGoal_.size(), 0.0f);
  chipDrag_ = -1;
  chipDragTarget_ = -1;
  chipDragDelta_ = POINT{0, 0};
  for (int i = 0; i < 4; ++i) {
    chipShift_[i] = 0.0f;
    chipShiftGoal_[i] = 0.0f;
  }
  BuildPage(page_);
  Layout();
  Repaint();
}

bool SettingsWindow::HandleListMouse(UINT message, LPARAM lParam) {
  const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
  // The screen rows of the Applications page. A press on a row lifts it: dragging rearranges the
  // screens while the rows it passes step aside, and a release without movement picks the screen.
  // The minus removes a screen (its entries fold into the neighbour); the + on the caption line
  // adds one.
  {
    const auto screenList = [this]() -> const Control* {
      for (const Control& c : controls_) {
        if (c.kind == Kind::ScreenList) return &c;
      }
      return nullptr;
    };

    if (screenDragPending_ && message != WM_LBUTTONDOWN) {
      const Control* screen = screenList();
      if (screen == nullptr || screen->rowHeight <= 0) {
        screenDragPending_ = false;
        screenDragActive_ = false;
        screenDrag_ = -1;
        screenDragTarget_ = -1;
        screenDragDelta_ = 0;
        return false;
      }
      const int rows = static_cast<int>(screen->options.size());
      if (message == WM_MOUSEMOVE && GetCapture() == hwnd_) {
        const int dy = pt.y - screenDragStart_.y;
        if (screenDragActive_ || dy > Scale(4, dpi_) || dy < -Scale(4, dpi_)) {
          screenDragActive_ = true;
          screenDragDelta_ = dy;   // the row travels with the pointer, not slot by slot
          // Quarter-row dead band: the target only moves once the pointer is properly inside the
          // next slot, so a pointer resting on a boundary cannot make the rows flutter.
          int target = std::clamp(screenDragTarget_, 0, std::max(0, rows - 1));
          const int rel = pt.y - screen->list.top;
          const int band = screen->rowHeight / 4;
          while (target + 1 < rows && rel >= (target + 1) * screen->rowHeight + band) ++target;
          while (target - 1 >= 0 && rel <= target * screen->rowHeight - band) --target;
          if (target != screenDragTarget_) {
            screenDragTarget_ = target;
            // Keep the live shifts: resetting them made the rows bounce through their old slot.
            if (static_cast<int>(screenShift_.size()) != rows) {
              screenShift_.assign(static_cast<size_t>(rows), 0.0f);
            }
            screenShiftGoal_.assign(static_cast<size_t>(rows), 0.0f);
            for (int i = 0; i < rows; ++i) {
              if (screenDragTarget_ > screenDrag_ && i > screenDrag_ && i <= screenDragTarget_) {
                screenShiftGoal_[static_cast<size_t>(i)] = -1.0f;
              } else if (screenDragTarget_ < screenDrag_ && i < screenDrag_ &&
                         i >= screenDragTarget_) {
                screenShiftGoal_[static_cast<size_t>(i)] = 1.0f;
              }
            }
            SetTimer(hwnd_, kChipTimerId, 15, nullptr);   // runs the step-aside ease
          }
          Repaint();
        }
        return true;
      }
      if (message == WM_LBUTTONUP) {
        const int from = screenDrag_;
        const int to = screenDragTarget_;
        const bool moved = screenDragActive_ && from >= 0 && to >= 0 && to < rows && to != from;
        screenDragPending_ = false;
        screenDragActive_ = false;
        screenDrag_ = -1;
        screenDragTarget_ = -1;
        screenDragDelta_ = 0;
        screenShift_.assign(static_cast<size_t>(rows), 0.0f);
        screenShiftGoal_.assign(static_cast<size_t>(rows), 0.0f);
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (moved) {
          if (callbacks_.onReorderScreens) callbacks_.onReorderScreens(from, to);
          // The screen being managed travels with its row, and so does the launcher's own page.
          const auto movedPage = [from, to](int page) {
            if (page == from) return to;
            if (from < to && page > from && page <= to) return page - 1;
            if (from > to && page >= to && page < from) return page + 1;
            return page;
          };
          addToPage_ = movedPage(addToPage_);
          draft_.launcherPage =
              std::clamp(movedPage(draft_.launcherPage), 0, std::max(0, rows - 1));
          Commit();
        } else {
          addToPage_ = std::clamp(from, 0, std::max(0, rows - 1));   // a click picks the screen
        }
        BuildPage(page_);
        Layout();
        Repaint();
        return true;
      }
      return true;   // the rest of the gesture belongs to the list
    }

    const Control* screen = screenList();
    const bool onPlus = screen != nullptr && pt.x >= screen->addRect.left &&
                        pt.x <= screen->addRect.right && pt.y >= screen->addRect.top &&
                        pt.y <= screen->addRect.bottom;
    int screenIndex = -1;
    const int screenRow = onPlus ? -1 : ScreenRowAt(pt, &screenIndex);

    if (message == WM_LBUTTONDOWN && onPlus) {
      const int screens = std::max(1, callbacks_.onScreenCount ? callbacks_.onScreenCount() : 1);
      if (screens < 9) {
        if (callbacks_.onAddScreen) callbacks_.onAddScreen();
        draft_.launcherPageCount = screens + 1;
        addToPage_ = screens;   // the new screen is empty: make it the one being filled
        Commit();
        BuildPage(page_);
        Layout();
        Repaint();
      }
      return true;
    }

    if (screenRow >= 0) {
      const Control& list = controls_[static_cast<size_t>(screenIndex)];
      const RECT minus = screenRow < static_cast<int>(list.minusRects.size())
                             ? list.minusRects[static_cast<size_t>(screenRow)]
                             : RECT{0, 0, 0, 0};
      const bool onMinus = minus.right > minus.left && PtInRect(&minus, pt) != FALSE;
      if (message == WM_LBUTTONDOWN) {
        if (onMinus) {
          // Entries first (the callback reads the count as it still is), then the count itself.
          if (callbacks_.onRemoveScreen) callbacks_.onRemoveScreen(screenRow);
          draft_.launcherPageCount = std::max(1, draft_.launcherPageCount - 1);
          draft_.launcherPage = std::clamp(draft_.launcherPage, 0, draft_.launcherPageCount - 1);
          if (addToPage_ > screenRow) addToPage_ -= 1;
          addToPage_ = std::clamp(addToPage_, 0, draft_.launcherPageCount - 1);
          Commit();
          BuildPage(page_);
          Layout();
        } else {
          // Lift the row. It only becomes a drag once the pointer travels; until then it is a
          // click waiting to pick this screen on release.
          screenDragPending_ = true;
          screenDragActive_ = false;
          screenDrag_ = screenRow;
          screenDragTarget_ = screenRow;
          screenDragStart_ = pt;
          screenDragDelta_ = 0;
          screenShift_.assign(list.options.size(), 0.0f);
          screenShiftGoal_.assign(list.options.size(), 0.0f);
          SetCapture(hwnd_);
        }
        Repaint();
        return true;
      }
      if (message == WM_MOUSEMOVE) {
        const bool dirty = hoverScreenRow_ != screenRow || hoverScreenMinus_ != onMinus ||
                           hoverScreenPlus_;
        hoverScreenRow_ = screenRow;
        hoverScreenMinus_ = onMinus;
        hoverScreenPlus_ = false;
        if (dirty) Repaint();
        return true;
      }
      if (message == WM_LBUTTONUP) return true;
      return false;
    }

    if (message == WM_MOUSEMOVE) {
      // The caption's + lives above the rows, so its hover is tracked on its own.
      const bool dirty = hoverScreenPlus_ != onPlus || hoverScreenRow_ != -1 || hoverScreenMinus_;
      hoverScreenPlus_ = onPlus;
      hoverScreenRow_ = -1;
      hoverScreenMinus_ = false;
      if (dirty) Repaint();
      if (onPlus) return true;
    }
  }

  int controlIndex = -1;
  const int row = ListRowAt(pt, &controlIndex);

  if (message == WM_LBUTTONDOWN) {
    if (row < 0) return false;
    if (controlIndex >= 0) {
      const Control& control = controls_[static_cast<size_t>(controlIndex)];
      const RECT badge = EntryPageBadgeRect(control, row);
      if (row < static_cast<int>(control.pages.size()) && pt.x >= badge.left &&
          pt.x <= badge.right && pt.y >= badge.top && pt.y <= badge.bottom) {
        // The badge cycles the entry through the screens; the row itself stays for dragging.
        const int screens = std::max(1, callbacks_.onScreenCount ? callbacks_.onScreenCount() : 1);
        int page = control.pages[static_cast<size_t>(row)] + 1;
        if (page >= screens) page = 0;
        if (callbacks_.onSetEntryPage) {
          callbacks_.onSetEntryPage(EntryIndexAt(control, row), page);
        }
        if (callbacks_.onReloadApps) callbacks_.onReloadApps();
        return true;
      }
    }
    manageIndex_ = row;
    dragRow_ = row;
    dragRowTarget_ = row;
    dragRowPending_ = true;
    dragRowStart_ = pt;
    appShift_.assign(controls_[static_cast<size_t>(controlIndex)].options.size(), 0.0f);
    appShiftGoal_.assign(controls_[static_cast<size_t>(controlIndex)].options.size(), 0.0f);
    SetCapture(hwnd_);
    Repaint();
    return true;
  }

  if (message == WM_MOUSEMOVE) {
    if (dragRowPending_ && (GetCapture() == hwnd_)) {
      const int dy = pt.y - dragRowStart_.y;
      if (dy > Scale(4, dpi_) || dy < -Scale(4, dpi_)) {
        {
          // Aim every row at its new slot; the timer eases them there, like the screens list.
          const Control* list = nullptr;
          for (const Control& c : controls_) {
            if (c.kind == Kind::AppList) {
              list = &c;
              break;
            }
          }
          const int count = list != nullptr ? static_cast<int>(list->options.size()) : 0;
          // A dead band of a quarter row either side of a slot boundary: without it the target
          // flapped whenever the pointer sat on the line between two slots, and every flap sent
          // the rows behind the one in hand back and forth (the tremble).
          int target = std::clamp(dragRowTarget_, 0, std::max(0, count - 1));
          if (list != nullptr && list->rowHeight > 0) {
            const int rel = pt.y - list->list.top;
            const int band = list->rowHeight / 4;
            while (target + 1 < count && rel >= (target + 1) * list->rowHeight + band) ++target;
            while (target - 1 >= 0 && rel <= target * list->rowHeight - band) --target;
          }
          if (target != dragRowTarget_) {
            dragRowTarget_ = target;
            // Keep the shifts the rows already have; zeroing them here snapped every row back to
            // its own slot for a frame and then eased it out again.
            if (static_cast<int>(appShift_.size()) != count) {
              appShift_.assign(static_cast<size_t>(count), 0.0f);
            }
            appShiftGoal_.assign(static_cast<size_t>(count), 0.0f);
            for (int i = 0; i < count; ++i) {
              if (dragRowTarget_ > dragRow_ && i > dragRow_ && i <= dragRowTarget_) {
                appShiftGoal_[static_cast<size_t>(i)] = -1.0f;
              } else if (dragRowTarget_ < dragRow_ && i < dragRow_ && i >= dragRowTarget_) {
                appShiftGoal_[static_cast<size_t>(i)] = 1.0f;
              }
            }
            SetTimer(hwnd_, kChipTimerId, 15, nullptr);
          }
        }
        // Follow the pointer, so the row is in hand instead of jumping a slot at a time.
        dragRowDelta_ = dy;
        Repaint();
      }
      return true;
    }
    const int hovered = row;
    bool badgeUnderPointer = false;
    if (row >= 0 && controlIndex >= 0) {
      const Control& control = controls_[static_cast<size_t>(controlIndex)];
      const RECT badge = EntryPageBadgeRect(control, row);
      badgeUnderPointer = row < static_cast<int>(control.pages.size()) && pt.x >= badge.left &&
                          pt.x <= badge.right && pt.y >= badge.top && pt.y <= badge.bottom;
    }
    if (hovered != hoverListRow_ || badgeUnderPointer != hoverBadge_) {
      hoverListRow_ = hovered;
      hoverBadge_ = badgeUnderPointer;
      Repaint();
    }
    return row >= 0;
  }

  if (message == WM_LBUTTONUP) {
    if (!dragRowPending_) return row >= 0;
    const int from = dragRow_;
    const int to = dragRowTarget_;
    const bool crossed = row >= 0 && controlIndex >= 0 &&
                         pt.x > controls_[static_cast<size_t>(controlIndex)].list.right -
                                    Scale(30, dpi_);
    dragRowPending_ = false;
    dragRow_ = -1;
    dragRowTarget_ = -1;
    dragRowDelta_ = 0;
    appShift_.assign(appShift_.size(), 0.0f);
    appShiftGoal_.assign(appShiftGoal_.size(), 0.0f);
    if (GetCapture() == hwnd_) ReleaseCapture();
    const Control* listControl = controlIndex >= 0 ? &controls_[static_cast<size_t>(controlIndex)]
                                                  : nullptr;
    if (crossed && callbacks_.onRemoveApplication) {
      callbacks_.onRemoveApplication(listControl != nullptr ? EntryIndexAt(*listControl, from) : from);
      if (callbacks_.onReloadApps) callbacks_.onReloadApps();
      return true;
    }
    if (from >= 0 && to >= 0 && from != to) {
      if (callbacks_.onReorderApps) {
        callbacks_.onReorderApps(listControl != nullptr ? EntryIndexAt(*listControl, from) : from,
                                 listControl != nullptr ? EntryIndexAt(*listControl, to) : to);
      }
      if (callbacks_.onReloadApps) callbacks_.onReloadApps();
      return true;
    }
    BuildPage(page_);
    Layout();
    Repaint();
    return true;
  }
  return false;
}

void SettingsWindow::Layout() {
  if (hwnd_ == nullptr) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  dpi_ = DpiForWindowSafe(hwnd_);
  const int navWidth = Scale(kNavWidth, dpi_);
  const int itemHeight = Scale(kNavItemHeight, dpi_);
  const int navTop = Scale(kNavTop, dpi_);

  for (int i = 0; i < 9; ++i) {
    navRects_[i] = RECT{Scale(12, dpi_), navTop + i * itemHeight, navWidth - Scale(12, dpi_),
                        navTop + i * itemHeight + itemHeight - Scale(4, dpi_)};
  }

  const int left = Scale(kContentLeft, dpi_);
  const int designRight = Scale(kContentRight, dpi_);
  const int limit = std::min(static_cast<int>(client.right) - Scale(20, dpi_),
                             Scale(kContentRight + 180, dpi_));
  const int right = std::max(designRight, limit);
  const int hintHeight = Scale(kRowHeightHint, dpi_);
  const int compactHeight = Scale(kRowHeightCompact, dpi_);
  const int gap = Scale(kRowGap, dpi_);
  const int firstRow = Scale(kFirstRowTop, dpi_);
  const int sectionHeight = Scale(kSectionHeight, dpi_);

  // One layout pass at a given scroll offset. Rows live flat inside a section container, which is
  // what gives the page its structure: one surface per group, not one card per setting.
  const float textK = std::max(1.0f, textScale_);
  const int rowHint = Scale(static_cast<int>(std::lround(56 * textK)), dpi_);
  const int rowFlat = Scale(static_cast<int>(std::lround(44 * textK)), dpi_);
  const int groupPad = Scale(16, dpi_);
  const int groupGap = Scale(16, dpi_);
  const int groupHead = Scale(static_cast<int>(std::lround(30 * textK)), dpi_);
  // Style C: every control on the page shares one column, so their left and right edges line up.
  const int ctlW = Scale(static_cast<int>(std::lround(300 * textK)), dpi_);

  auto pass = [&](int offset) {
    int y = firstRow - offset;
    groups_.clear();
    rowGroup_.assign(controls_.size(), -1);
    int openGroup = -1;   // index into groups_
    auto closeGroup = [&](int bottom) {
      if (openGroup < 0) return;
      groups_[static_cast<size_t>(openGroup)].rect.bottom = bottom;
    };
    auto beginGroup = [&](const std::wstring& title, int top) {
      GroupRect group;
      group.title = title;
      group.rect = RECT{left, top, right, top};
      group.header = RECT{left + groupPad, top + Scale(14, dpi_), right - groupPad,
                          top + Scale(14, dpi_) + groupHead};
      groups_.push_back(group);
      openGroup = static_cast<int>(groups_.size()) - 1;
      return openGroup;
    };

    for (size_t controlIndex = 0; controlIndex < controls_.size(); ++controlIndex) {
      Control& control = controls_[controlIndex];
      if (control.kind == Kind::ScreenList) {
        const int rowH = Scale(46, dpi_);
        const int padY = Scale(6, dpi_);
        const int count = static_cast<int>(control.options.size());
        control.card = RECT{left, y, right, y + count * rowH + padY * 2};
        // The + sits on the section's caption line, opposite the title, right-aligned.
        const RECT head = openGroup >= 0 ? groups_[static_cast<size_t>(openGroup)].header
                                         : RECT{left, y, right, y};
        const int plus = Scale(24, dpi_);
        const int plusMid = (head.top + head.bottom) / 2;
        control.addRect = RECT{head.right - plus, plusMid - plus / 2, head.right,
                               plusMid + plus / 2};
        control.list = RECT{left + Scale(8, dpi_), y + padY, right - Scale(8, dpi_),
                            y + padY + count * rowH};
        control.rowHeight = rowH;
        control.minusRects.clear();
        const int minus = Scale(22, dpi_);
        for (int i = 0; i < count; ++i) {
          const int rowTop = control.list.top + i * rowH;
          // One screen is the floor: no minus, and no hit area where it would have been.
          if (count <= 1) {
            control.minusRects.push_back(RECT{0, 0, 0, 0});
          } else {
            control.minusRects.push_back(RECT{control.list.right - Scale(10, dpi_) - minus,
                                              rowTop + (rowH - minus) / 2,
                                              control.list.right - Scale(10, dpi_),
                                              rowTop + (rowH + minus) / 2});
          }
        }
        y = control.card.bottom + gap;
        continue;
      }
      if (control.kind == Kind::AppList) {
        const int rowH = Scale(52, dpi_);
        const int padY = Scale(6, dpi_);
        const int height = static_cast<int>(control.options.size()) * rowH + padY * 2;
        control.card = RECT{left, y, right, y + height};
        control.list = RECT{left + Scale(8, dpi_), y + padY, right - Scale(8, dpi_),
                            y + padY + static_cast<int>(control.options.size()) * rowH};
        control.rowHeight = rowH;
        y = control.card.bottom + gap;
        continue;
      }
      if (control.kind == Kind::CommandBar) {
        const int height = Scale(56, dpi_);
        control.card = RECT{left, y, right, y + height};
        control.rect = control.card;
        const int pad = Scale(10, dpi_);
        const int gap = Scale(8, dpi_);
        const int chipWidth = (right - left - pad * 2 - gap * 3) / 4;
        for (int i = 0; i < 4; ++i) {
          const int x = left + pad + i * (chipWidth + gap);
          chipRects_[i] = RECT{x, y + Scale(10, dpi_), x + chipWidth,
                               y + Scale(46, dpi_)};
        }
        y = control.card.bottom + gap;
        continue;
      }
      if (control.kind == Kind::PagerCard) {
        // Three to a line: the cells stay wide enough that no preview spills past its card.
        const int count = PagerStyleCount();
        const int cols = 3;
        const int rowsCount = (count + cols - 1) / cols;
        const int inset = openGroup >= 0 ? groupPad : 0;
        const int gapX = Scale(12, dpi_);
        const int gapY = Scale(7, dpi_);
        const int pad = Scale(12, dpi_);
        // The grid is the last block on this page: let the four rows grow into whatever height is
        // left between here and the fold, so the previews get as much room as the window allows.
        // Three per line, so the cells are wide; a fixed 150 keeps them from turning into slabs
        // when the text scale is up, and the stretch only spends spare room when there is some.
        const int natural = Scale(150, dpi_);
        const int roomForGrid =
            static_cast<int>(client.bottom) - Scale(16, dpi_) - (y + offset) - pad * 2 - (rowsCount - 1) * gapY;
        const int fit = rowsCount > 0 ? roomForGrid / rowsCount : natural;
        const int cardH = std::clamp(fit, natural, Scale(150, dpi_));
        const int innerLeft = left + inset + pad;
        const int innerRight = right - inset - pad;
        const int cellW = (innerRight - innerLeft - (cols - 1) * gapX) / cols;
        control.card =
            RECT{left + inset, y, right - inset, y + pad * 2 + rowsCount * (cardH + gapY) - gapY};
        control.rect = control.card;
        control.optionRects.clear();
        control.options.clear();
        for (int i = 0; i < count; ++i) {
          const int col = i % cols;
          const int row = i / cols;
          const int x = innerLeft + col * (cellW + gapX);
          const int top = control.card.top + pad + row * (cardH + gapY);
          control.optionRects.push_back(RECT{x, top, x + cellW, top + cardH});
          // Just the name: the letter/digit key stays in the table, not on the card.
          control.options.push_back(std::wstring(PagerStyleAt(i).name));
        }
        y = control.card.bottom + gap;
        continue;
      }
      if (control.kind == Kind::FontList) {
        // Added fonts: two cards per line, each with its own minus on the right.
        const int inset = openGroup >= 0 ? groupPad : 0;
        const int gapX = Scale(8, dpi_);
        const int gapY = Scale(8, dpi_);
        const int cardH = Scale(static_cast<int>(std::lround(38 * textK)), dpi_);
        const int left0 = left + inset + Scale(16, dpi_);
        const int right0 = right - inset - Scale(16, dpi_);
        const int cardW = (right0 - left0 - gapX) / 2;
        const int count = static_cast<int>(control.options.size());
        const int rows = std::max(1, (count + 1) / 2);
        const int header = Scale(22, dpi_);
        const int pad = Scale(12, dpi_);
        const int height = pad * 2 + header + rows * (cardH + gapY) - gapY;
        control.card = RECT{left + inset, y, right - inset, y + height};
        control.rect = control.card;
        control.optionRects.clear();
        control.minusRects.clear();
        const int top = control.card.top + pad + header;
        for (int i = 0; i < count; ++i) {
          const int col = i % 2;
          const int row = i / 2;
          const int x = left0 + col * (cardW + gapX);
          const int cardTop = top + row * (cardH + gapY);
          control.optionRects.push_back(RECT{x, cardTop, x + cardW, cardTop + cardH});
          const int minus = Scale(22, dpi_);
          control.minusRects.push_back(RECT{x + cardW - minus - Scale(6, dpi_),
                                            cardTop + (cardH - minus) / 2,
                                            x + cardW - Scale(6, dpi_), cardTop + (cardH + minus) / 2});
        }
        y = control.card.bottom + gap;
        continue;
      }

      if (control.kind == Kind::Palette) {
        if (control.optionGlyphs.empty()) {   // hidden: no space, no hit area
          control.card = RECT{left, y, right, y};
          control.rect = control.card;
          control.optionRects.clear();
          continue;
        }
        const int inset = openGroup >= 0 ? groupPad : 0;
        const int wantedLeft = left + inset + Scale(16, dpi_);
        PaletteLayout layout = BuildPaletteLayout(static_cast<int>(control.optionGlyphs.size()),
                                                  wantedLeft, y, right - inset, textScale_, dpi_);
        const int dx = wantedLeft - layout.box.left;
        const int dy = 0;
        auto shifted = [&](RECT rect) {
          rect.left += dx;
          rect.right += dx;
          rect.top += dy;
          rect.bottom += dy;
          return rect;
        };
        layout.box = shifted(layout.box);
        layout.strip = shifted(layout.strip);
        control.card = RECT{layout.box.left - Scale(16, dpi_), layout.box.top,
                            layout.box.right + Scale(16, dpi_), layout.box.bottom};
        control.rect = control.card;
        control.optionRects.clear();
        for (const RECT& cell : layout.cells) control.optionRects.push_back(shifted(cell));
        paletteStrip_ = layout.strip;
        y = control.card.bottom + gap;
        continue;
      }

      if (control.kind == Kind::Section) {
        closeGroup(y - Scale(6, dpi_));
        y += groupGap;
        const int group = beginGroup(control.label, y);
        rowGroup_[controlIndex] = group;
        control.card = groups_[static_cast<size_t>(group)].header;
        y = control.card.bottom + Scale(6, dpi_);
        continue;
      }
      if (control.kind == Kind::Info) {
        const int lines =
            1 + static_cast<int>(std::count(control.label.begin(), control.label.end(), L'\n'));
        control.card = RECT{left, y, right, y + lines * Scale(21, dpi_) + Scale(8, dpi_)};
        y = control.card.bottom + gap;
        continue;
      }

      const bool hasHint = !control.hint.empty();
      const bool grouped = openGroup >= 0;
      const int inset = grouped ? groupPad : 0;
      const int height = grouped ? (hasHint ? rowHint : rowFlat) : (hasHint ? hintHeight : compactHeight);
      const int rowLeft = left + inset;
      const int rowRight = right - inset;
      control.card = RECT{rowLeft, y, rowRight, y + height};
      control.rowHeight = height;
      if (grouped) {
        rowGroup_[controlIndex] = openGroup;
        groups_[static_cast<size_t>(openGroup)].lastRow = static_cast<int>(controlIndex);
        groups_[static_cast<size_t>(openGroup)].rect.bottom = y + height;
      }
      const int centerY = control.card.top + height / 2;

      switch (control.kind) {
        case Kind::Toggle:
        case Kind::Button:
          control.rect = control.card;
          break;
        case Kind::Stepper: {
          const int w = Scale(static_cast<int>(std::lround(118 * textK)), dpi_);
          const int h = Scale(static_cast<int>(std::lround(30 * textK)), dpi_);
          control.rect = RECT{control.card.right - Scale(18, dpi_) - w, centerY - h / 2,
                              control.card.right - Scale(18, dpi_), centerY + h / 2};
          break;
        }
        case Kind::Picker: {
          const int h = Scale(static_cast<int>(std::lround(34 * textK)), dpi_);
          const int addSize = control.hasAddButton ? Scale(static_cast<int>(std::lround(30 * textK)), dpi_) : 0;
          const int addGap = control.hasAddButton ? Scale(8, dpi_) : 0;
          const int right = control.card.right - Scale(18, dpi_);
          const int w = std::max(Scale(120, dpi_), ctlW - addSize - addGap);
          control.rect = RECT{right - addSize - addGap - w, centerY - h / 2, right - addSize - addGap,
                              centerY + h / 2};
          if (control.hasAddButton) {
            const int side = addSize;
            control.addRect = RECT{right - side, centerY - side / 2, right, centerY + side / 2};
          }
          break;
        }
        case Kind::Cycle: {
          const int w = ctlW;
          const int h = Scale(34, dpi_);
          control.rect = RECT{control.card.right - Scale(18, dpi_) - w, centerY - h / 2,
                              control.card.right - Scale(18, dpi_), centerY + h / 2};
          break;
        }
        case Kind::Palette:
          control.rect = control.card;   // hit-tested cell by cell
          break;
        case Kind::Segment: {
          // Style C: the options live in one recessed track. Normally the track is exactly as wide as
          // the control column so every row lines up. When a long set (the seven shutter styles at a
          // large text size) would wrap, the track borrows room from the label column - only as far
          // left as the caption and its description leave free - and gives the pills a slightly
          // tighter padding, so the options stay on ONE line. It wraps only when even that is short.
          const int count = std::max(1, static_cast<int>(control.options.size()));
          const int pillGap = Scale(6, dpi_);
          const int tightGap = Scale(4, dpi_);
          const int trackPad = Scale(4, dpi_);
          const int pillHeight = Scale(static_cast<int>(std::lround(30 * textK)), dpi_);
          const int lineGap = Scale(6, dpi_);
          const int rightEdge = control.card.right - Scale(18, dpi_);

          auto measurePills = [&](int padX, int gap, std::vector<int>& widths) {
            widths.clear();
            widths.reserve(static_cast<size_t>(count));
            int total = trackPad * 2;
            for (const std::wstring& option : control.options) {
              // Measured at the size and weight the label is really drawn with (12.5, semibold for
              // the chosen one): measuring at 12.0/500 made every pill ~4% too narrow and the labels
              // ran into each other once a row was full.
              const float textWidth = Gfx::MeasureTextWidth(option, LabelFormat(12.5f, 600));
              const int w = std::max(Scale(36, dpi_),
                                     static_cast<int>(std::ceil(textWidth)) + Scale(padX, dpi_));
              widths.push_back(w);
              total += w;
            }
            total += gap * (count - 1);
            return total;
          };

          // How far left the track may reach without touching the caption or its description, and how
          // far if the description is allowed to take a second line instead.
          const float labelW = Gfx::MeasureTextWidth(control.label, LabelFormat(12.5f, 500));
          const float hintW =
              hasHint ? Gfx::MeasureTextWidth(control.hint, LabelFormat(10.5f, 400)) : 0.0f;
          const int textStart = control.card.left + Scale(18, dpi_);
          const int sideGap = Scale(14, dpi_);
          const int borrowedW = std::max(
              ctlW, rightEdge - textStart - static_cast<int>(std::ceil(std::max(labelW, hintW))) -
                        sideGap);
          const int wrappedHintW =
              std::max(ctlW, rightEdge - textStart - static_cast<int>(std::ceil(labelW)) - sideGap);

          std::vector<int> pillWidths;
          std::vector<int> tightWidths;
          int pillGapNow = pillGap;
          int trackW = ctlW;
          const int normalW = measurePills(24, pillGap, pillWidths);
          const int tightW = measurePills(14, tightGap, tightWidths);
          if (normalW <= ctlW) {
            // Fits the shared column as before: nothing changes for the ordinary rows.
          } else if (normalW <= borrowedW) {
            trackW = normalW;   // one line, natural widths, room borrowed from the caption column
          } else if (tightW <= borrowedW) {
            pillWidths = tightWidths;
            pillGapNow = tightGap;
            trackW = tightW;    // one line with a slightly tighter pill padding
          } else if (normalW <= wrappedHintW) {
            trackW = normalW;   // one line; the description wraps to a second line underneath
          } else if (tightW <= wrappedHintW) {
            pillWidths = tightWidths;
            pillGapNow = tightGap;
            trackW = tightW;
          }
          const int pillAvail = std::max(Scale(80, dpi_), trackW - trackPad * 2);

          std::vector<std::vector<int>> linesOfPills;
          std::vector<int> line;
          int used = 0;
          for (int i = 0; i < count; ++i) {
            const int w = pillWidths[static_cast<size_t>(i)];
            const int needed = line.empty() ? w : used + pillGapNow + w;
            if (!line.empty() && needed > pillAvail) {
              linesOfPills.push_back(line);
              line.clear();
              used = 0;
            }
            used = line.empty() ? w : used + pillGapNow + w;
            line.push_back(i);
          }
          if (!line.empty()) linesOfPills.push_back(line);

          // One line fills the column (the spare is shared in proportion to the labels). A row that
          // has to wrap keeps its natural pill widths, right-aligned: stretching several lines to the
          // full column made the shorter line look like a different control.
          std::vector<int> wide = pillWidths;
          for (const std::vector<int>& row : linesOfPills) {
            if (linesOfPills.size() > 1) break;
            int total = 0;
            for (int idx : row) total += pillWidths[static_cast<size_t>(idx)];
            if (total <= 0) continue;
            const int gaps = pillGapNow * (static_cast<int>(row.size()) - 1);
            const int spare = pillAvail - gaps - total;
            if (spare <= 0) continue;
            int handed = 0;
            for (size_t k = 0; k < row.size(); ++k) {
              const int idx = row[k];
              int add = (k + 1 == row.size()) ? (spare - handed)
                                              : (spare * pillWidths[static_cast<size_t>(idx)] / total);
              wide[static_cast<size_t>(idx)] += add;
              handed += add;
            }
          }

          const int lineCount = static_cast<int>(linesOfPills.size());
          const int stackHeight = lineCount * pillHeight + (lineCount - 1) * lineGap;
          const int wanted = stackHeight + Scale(14, dpi_);
          if (wanted > control.card.bottom - control.card.top) {
            control.card.bottom = control.card.top + wanted;   // the row grows for a second line
          }
          const int top = control.card.top + (control.card.bottom - control.card.top - stackHeight) / 2;

          control.optionRects.assign(static_cast<size_t>(count), RECT{});
          for (int l = 0; l < lineCount; ++l) {
            const std::vector<int>& row = linesOfPills[static_cast<size_t>(l)];
            int x = rightEdge - trackPad;
            const int lineTop = top + l * (pillHeight + lineGap);
            for (int k = static_cast<int>(row.size()) - 1; k >= 0; --k) {
              const int idx = row[static_cast<size_t>(k)];
              const int w = wide[static_cast<size_t>(idx)];
              x -= w;
              control.optionRects[static_cast<size_t>(idx)] = RECT{x, lineTop, x + w, lineTop + pillHeight};
              x -= pillGapNow;
            }
          }
          control.rect = RECT{rightEdge - trackW, top - trackPad, rightEdge, top + stackHeight + trackPad};
          break;
        }

        case Kind::Slider: {
          const int w = ctlW;
          const int h = Scale(static_cast<int>(std::lround(34 * textK)), dpi_);
          control.rect = RECT{control.card.right - Scale(18, dpi_) - w, centerY - h / 2,
                              control.card.right - Scale(18, dpi_), centerY + h / 2};
          break;
        }
      default:
          control.rect = control.card;
          break;
      }

      // Text area: never overlaps the control. Toggles occupy a fixed zone on the right,
      // so their label is bounded by the pill rather than by `rect` (which is the card).
      const int textLeft = control.card.left + Scale(18, dpi_);
      int textRight = 0;
      if (control.kind == Kind::Toggle) {
        textRight = control.card.right - Scale(18 + 46 + 16, dpi_);
      } else if (control.kind == Kind::Button) {
        textRight = control.card.right - Scale(18, dpi_);
      } else {
        // 18 rather than 24: the caption keeps a clear gap to the control but gains a few pixels, so a
        // single-line description is not pushed onto a second line when a wide control borrows room.
        textRight = control.rect.left - Scale(18, dpi_);
      }
      if (textRight < textLeft + Scale(60, dpi_)) textRight = textLeft + Scale(60, dpi_);
      control.labelBox = RECT{textLeft, control.card.top, textRight, control.card.bottom};

      // Text that does not fit on one line takes a second line instead of being clipped, and the row
      // grows by exactly as many lines as it needs, so the control stays centred against the text.
      if (control.kind != Kind::Button) {
        const int available = control.labelBox.right - control.labelBox.left;
        const float labelWidth = Gfx::MeasureTextWidth(control.label, LabelFormat(12.5f, 500));
        control.labelLines = labelWidth > static_cast<float>(available) * 0.97f ? 2 : 1;
        control.hintLines = 1;
        if (hasHint) {
          const float hintWidth = Gfx::MeasureTextWidth(control.hint, LabelFormat(10.5f, 400));
          control.hintLines = hintWidth > static_cast<float>(available) * 0.97f ? 2 : 1;
        }
        // Required height: the label and the hint each get their own scaled line height, so a
        // two-line label can never squeeze the description out of the row.
        const float px = static_cast<float>(dpi_) / 96.0f;
        const int labelLine = static_cast<int>(std::lround(21.0f * px * textScale_));
        const int hintLine = static_cast<int>(std::lround(17.0f * px * textScale_));
        const int padY = static_cast<int>(std::lround(8.0f * px * textScale_));
        const int needed = padY * 2 + control.labelLines * labelLine +
                           (hasHint ? control.hintLines * hintLine : 0);
        const int extra =
            needed > (control.card.bottom - control.card.top)
                ? needed - (control.card.bottom - control.card.top)
                : 0;
        if (extra > 0) {
          control.card.bottom += extra;
          control.rect.top += extra / 2;
          control.rect.bottom += extra / 2;
          control.labelBox.bottom += extra;
          if (controlIndex < rowGroup_.size() && rowGroup_[controlIndex] >= 0) {
            groups_[static_cast<size_t>(rowGroup_[controlIndex])].rect.bottom = control.card.bottom;
          }
        }
      }
      y = control.card.bottom + gap;
    }
    return y + offset;  // unscrolled content height
  };

  contentHeight_ = pass(scroll_);
  viewportHeight_ = static_cast<int>(client.bottom) - firstRow - Scale(16, dpi_);
  maxScroll_ = std::max(0, contentHeight_ - firstRow - viewportHeight_);
  if (scroll_ > maxScroll_) {
    scroll_ = maxScroll_;
    pass(scroll_);
  }
  if (scroll_ < 0) {
    scroll_ = 0;
    pass(0);
  }

  if (logger_ != nullptr) {
    // The preview re-lays the page once a second; only a changed layout is worth a log line.
    std::wstring signature;
    for (const Control& control : controls_) {
      signature += control.label + L":" + std::to_wstring(control.rect.left) + L"," +
                   std::to_wstring(control.rect.top) + L"," +
                   std::to_wstring(control.rect.right) + L"," +
                   std::to_wstring(control.rect.bottom) + L";";
    }
    if (signature == loggedLayout_) return;
    loggedLayout_ = signature;
    for (const Control& control : controls_) {
      if (control.label == L"Add to screen") {
        logger_(L"Layout: add to screen row " + std::to_wstring(control.rect.left) + L"," +
                std::to_wstring(control.rect.top) + L" " +
                std::to_wstring(control.rect.right - control.rect.left) + L"x" +
                std::to_wstring(control.rect.bottom - control.rect.top));
      }
      if (control.label == L"Bead colour") {
        logger_(L"Layout: bead colour row " + std::to_wstring(control.rect.left) + L"," +
                std::to_wstring(control.rect.top) + L" " +
                std::to_wstring(control.rect.right - control.rect.left) + L"x" +
                std::to_wstring(control.rect.bottom - control.rect.top));
      }
      if (control.kind != Kind::PagerCard) continue;
      const int cellH = control.optionRects.empty()
                            ? 0
                            : control.optionRects[0].bottom - control.optionRects[0].top;
      std::wstring cells;
      for (const RECT& cell : control.optionRects) {
        cells += L" [" + std::to_wstring(cell.left) + L"," + std::to_wstring(cell.top) + L" " +
                 std::to_wstring(cell.right - cell.left) + L"x" +
                 std::to_wstring(cell.bottom - cell.top) + L"]";
      }
      logger_(L"Layout: style grid cells" + cells);
      logger_(L"Layout: style grid y " + std::to_wstring(control.card.top) + L".." +
              std::to_wstring(control.card.bottom) + L", cell " + std::to_wstring(cellH) +
              L", content " + std::to_wstring(contentHeight_) + L", viewport " +
              std::to_wstring(viewportHeight_) + L", maxScroll " + std::to_wstring(maxScroll_) +
              L", client " + std::to_wstring(static_cast<int>(client.bottom)));
    }
  }
}


void SettingsWindow::Repaint() {
  if (hwnd_ == nullptr) return;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::PreviewDraft() {
  Settings preview = draft_;
  SettingsSanitize(preview);
  if (callbacks_.onSettingsPreview) callbacks_.onSettingsPreview(preview);
}

void SettingsWindow::SyncBeadRow(unsigned rgb) {
  // The row's chip reads colourValue, so it has to follow the pick or it keeps the old swatch.
  for (Control& control : controls_) {
    if (control.label == L"Bead colour") {
      control.colourValue = rgb & 0xFFFFFF;
      return;
    }
  }
}

void SettingsWindow::ReportBeadColour() {
  if (logger_ == nullptr) return;
  wchar_t hex[16]{};
  swprintf_s(hex, L"#%06X", draft_.pagerColour & 0xFFFFFF);
  logger_(std::wstring(L"Beads: colour is now ") + hex + L".");
  Repaint();
}

void SettingsWindow::Commit() {
  SettingsSanitize(draft_);
  if (callbacks_.onSettingsChanged) callbacks_.onSettingsChanged(draft_);
}

void SettingsWindow::Paint() {
  PAINTSTRUCT ps{};
  HDC dc = BeginPaint(hwnd_, &ps);
  if (dc != nullptr) PaintInto(dc);
  EndPaint(hwnd_, &ps);
}

// The whole frame, drawn into any DC. Paint() feeds it the window's paint DC; DebugSnapshot feeds it
// a memory DC so the frame can be saved to a PNG without touching the desktop.
void SettingsWindow::PaintInto(HDC dc) {
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int width = static_cast<int>(client.right);
  const int height = static_cast<int>(client.bottom);

  if (canvas_ == nullptr && Gfx::D2D() != nullptr) {
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    Gfx::D2D()->CreateDCRenderTarget(&props, &canvas_);
  }
  if (canvas_ == nullptr) {
    // No Direct2D target: fill with the theme colour, never COLOR_WINDOW, which is the white page
    // that showed up when the target could not be created.
    const ThemePalette& fallback = Theme::Instance().Palette();
    HBRUSH brush = CreateSolidBrush(RGB((fallback.surface >> 16) & 0xFF,
                                       (fallback.surface >> 8) & 0xFF, fallback.surface & 0xFF));
    FillRect(dc, &client, brush);
    DeleteObject(brush);
    return;
  }
  const RECT bindRect{0, 0, width, height};
  if (FAILED(canvas_->BindDC(dc, &bindRect))) {
    // A stale target can fail to bind: drop it so the next paint builds a fresh one, and keep the
    // window in the theme colour instead of leaving it blank.
    canvas_.Reset();
    const ThemePalette& fallback = Theme::Instance().Palette();
    HBRUSH brush = CreateSolidBrush(RGB((fallback.surface >> 16) & 0xFF,
                                       (fallback.surface >> 8) & 0xFF, fallback.surface & 0xFF));
    FillRect(dc, &client, brush);
    DeleteObject(brush);
    return;
  }

  canvas_->BeginDraw();
  canvas_->SetTransform(D2D1::Matrix3x2F::Identity());
  canvas_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  // Grayscale text: the window is drawn onto a transparent surface, where ClearType would fringe.
  canvas_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

  const ThemePalette& palette = Theme::Instance().Palette();
  const float s = static_cast<float>(dpi_) / 96.0f;
  const ColorF background = Rgba(palette.surface, 1.0f);
  canvas_->Clear(D2D1::ColorF(background.r, background.g, background.b, 1.0f));

  const int navWidth = Scale(kNavWidth, dpi_);
  // Two surfaces: a darker rail and a slightly lighter content area, split by a hairline.
  FillRoundRect(canvas_.Get(),
                D2D1::RectF(static_cast<float>(navWidth), 0.0f, static_cast<float>(width),
                            static_cast<float>(height)),
                0.0f, Rgba(palette.dark ? 0x1D1E23 : 0xFFFFFF, 1.0f));
  FillRoundRect(canvas_.Get(),
                D2D1::RectF(0.0f, 0.0f, static_cast<float>(navWidth), static_cast<float>(height)),
                0.0f, Rgba(palette.dark ? 0x191A1E : 0xF3F4F6, 1.0f));
  FillRoundRect(canvas_.Get(),
                D2D1::RectF(static_cast<float>(navWidth), 0.0f, static_cast<float>(navWidth) + 1.0f,
                            static_cast<float>(height)),
                0.0f, Rgba(palette.dark ? 0xFFFFFF : 0x20232A, palette.dark ? 0.07f : 0.09f));

  // Wordmark in the rail.
  IDWriteTextFormat* wordmark = TextFormat(16.0f * s, 600, 0);
  DrawLabel(canvas_.Get(), L"TaskTile", wordmark,
            D2D1::RectF(static_cast<float>(Scale(22, dpi_)), static_cast<float>(Scale(26, dpi_)),
                        static_cast<float>(navWidth - Scale(12, dpi_)),
                        static_cast<float>(Scale(52, dpi_))),
            SetAlpha(Rgba(palette.text, 1.0f), 1.0f));
  DrawLabel(canvas_.Get(), L"1.0.0", TextFormat(11.0f * s, 400, 0),
            D2D1::RectF(static_cast<float>(Scale(22, dpi_)), static_cast<float>(Scale(52, dpi_)),
                        static_cast<float>(navWidth - Scale(12, dpi_)),
                        static_cast<float>(Scale(72, dpi_))),
            SetAlpha(Rgba(palette.textMuted, 1.0f), 0.9f));

  for (int i = 0; i < 9; ++i) {
    const RECT& item = navRects_[i];
    const bool selected = i == page_;
    POINT cursor{};
    GetCursorPos(&cursor);
    ScreenToClient(hwnd_, &cursor);
    const bool hovered = !selected && PtInRect(&item, cursor) != 0;
    if (selected || hovered) {
      FillRoundRect(
          canvas_.Get(),
          D2D1::RectF(static_cast<float>(item.left), static_cast<float>(item.top),
                      static_cast<float>(item.right), static_cast<float>(item.bottom)),
          8.0f * s,
          SetAlpha(Rgba(palette.accent, 1.0f), selected ? (palette.dark ? 0.14f : 0.12f) : 0.05f));
    }
    // Style D: every icon sits on a small glass tile. Inactive tiles are a quiet dark (or, in the
    // light theme, a light) plate with a hairline rim; the active one is lit in the accent.
    const float tileSide = 30.0f * s;
    const float tileLeft = static_cast<float>(item.left) + 8.0f * s;
    const float tileTop =
        static_cast<float>(item.top) + (static_cast<float>(item.bottom - item.top) - tileSide) / 2.0f;
    const D2D1_RECT_F tile =
        D2D1::RectF(tileLeft, tileTop, tileLeft + tileSide, tileTop + tileSide);
    const float tileRadius = 9.0f * s;
    const ColorF accent = Rgba(palette.accent, 1.0f);
    const ColorF white{1.0f, 1.0f, 1.0f, 1.0f};
    unsigned glyphInk = palette.dark ? 0xE4E7EC : 0x2B3038;
    if (selected) {
      // The glyph on a lit tile is white unless the accent is pale, where it turns dark.
      const float lum = 0.299f * accent.r + 0.587f * accent.g + 0.114f * accent.b;
      glyphInk = lum > 0.60f ? 0x15171B : 0xFFFFFF;
      DrawSoftGlow(canvas_.Get(),
                   D2D1::RectF(tile.left + 1.0f * s, tile.top + 2.0f * s, tile.right - 1.0f * s,
                               tile.bottom + 1.5f * s),
                   tileRadius, 3.5f * s, SetAlpha(accent, palette.dark ? 0.42f : 0.30f), 4);
      FillGradientRoundRect(canvas_.Get(), tile, tileRadius,
                            SetAlpha(MixColors(accent, white, 0.30f), 1.0f), accent);
      FillRoundRect(canvas_.Get(),
                    D2D1::RectF(tile.left + tileRadius * 0.6f, tile.top + 1.0f * s,
                                tile.right - tileRadius * 0.6f, tile.top + 1.0f * s + s),
                    0.5f * s, SetAlpha(white, 0.30f));
      StrokeRoundRect(canvas_.Get(), tile, tileRadius, SetAlpha(accent, 0.9f), 1.0f * s);
    } else {
      // Light theme: the plate is lighter than the rail and the glyph is dark. The glyph used to be
      // white here too, which is exactly why it vanished against the light tile. A soft contact
      // shadow plus a slightly deeper lower stop keeps the plate readable on a pale rail as well.
      DrawSoftGlow(canvas_.Get(),
                   D2D1::RectF(tile.left + 1.0f * s, tile.top + 1.8f * s, tile.right - 1.0f * s,
                               tile.bottom + 1.8f * s),
                   tileRadius, 2.4f * s, SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f},
                                                  palette.dark ? 0.32f : 0.13f),
                   3);
      FillGradientRoundRect(canvas_.Get(), tile, tileRadius,
                            palette.dark ? Rgba(0x373941, hovered ? 1.0f : 0.94f)
                                         : Rgba(0xFFFFFF, 1.0f),
                            palette.dark ? Rgba(0x272930, hovered ? 1.0f : 0.94f)
                                         : Rgba(0xE2E6EE, 1.0f));
      StrokeRoundRect(canvas_.Get(), tile, tileRadius,
                      palette.dark ? SetAlpha(white, 0.10f) : SetAlpha(Rgba(0x12161E, 1.0f), 0.14f),
                      1.0f * s);
      FillRoundRect(canvas_.Get(),
                    D2D1::RectF(tile.left + tileRadius * 0.6f, tile.top + 1.0f * s,
                                tile.right - tileRadius * 0.6f, tile.top + 1.0f * s + s),
                    0.5f * s, SetAlpha(white, palette.dark ? 0.10f : 0.9f));
    }
    const float iconSide = 18.0f * s;
    const float iconLeft = tileLeft + (tileSide - iconSide) / 2.0f;
    const float iconTop = tileTop + (tileSide - iconSide) / 2.0f;
    DrawGlyph(canvas_.Get(), kPageGlyphs[i],
              D2D1::RectF(iconLeft, iconTop, iconLeft + iconSide, iconTop + iconSide),
              Rgba(glyphInk, 1.0f), 1.75f * s);

    DrawLabel(canvas_.Get(), kPageNames[i],
              TextFormat(12.5f * s, selected ? 600 : 500, 0),
              D2D1::RectF(tileLeft + tileSide + 9.0f * s, static_cast<float>(item.top),
                          static_cast<float>(item.right), static_cast<float>(item.bottom)),
              SetAlpha(Rgba(selected ? palette.text : palette.textMuted, 1.0f),
                       selected ? 1.0f : 0.9f));
  }

  // Page header.
  DrawLabel(canvas_.Get(), kPageNames[page_], TextFormat(23.0f * s, 600, 0),
            D2D1::RectF(static_cast<float>(Scale(kContentLeft, dpi_)),
                        static_cast<float>(Scale(kHeaderTitleTop, dpi_)),
                        static_cast<float>(width - Scale(24, dpi_)),
                        static_cast<float>(Scale(kHeaderTitleTop + 32, dpi_))),
            SetAlpha(Rgba(palette.text, 1.0f), 1.0f));
  DrawLabel(canvas_.Get(), kPageSubtitles[page_], TextFormat(12.5f * s, 400, 0),
            D2D1::RectF(static_cast<float>(Scale(kContentLeft, dpi_)),
                        static_cast<float>(Scale(kHeaderTitleTop + 34, dpi_)),
                        static_cast<float>(width - Scale(24, dpi_)),
                        static_cast<float>(Scale(kHeaderTitleTop + 56, dpi_))),
            SetAlpha(Rgba(palette.textMuted, 1.0f), 0.95f));

  IDWriteTextFormat* labelFormat = TextFormat(12.5f * s, 500, 0);
  IDWriteTextFormat* hintFormat = TextFormat(10.5f * s, 400, 0);
  const ColorF textColor = SetAlpha(Rgba(palette.text, 1.0f), 0.97f);
  const ColorF mutedColor = SetAlpha(Rgba(palette.textMuted, 1.0f), 0.95f);

  // Section containers: one quiet surface per group, drawn before its rows so the rows sit on it.
  // This is the structural change - no more one card per setting.
  for (const GroupRect& group : groups_) {
    if (group.rect.bottom <= group.rect.top) continue;
    const D2D1_RECT_F box = D2D1::RectF(
        static_cast<float>(group.rect.left), static_cast<float>(group.rect.top),
        static_cast<float>(group.rect.right), static_cast<float>(group.rect.bottom));
    // A quiet slab: soft shadow to lift it off the page, a gentle vertical ramp so it does not
    // read as flat paint, and a hairline rim. No top catch-light - the cards stay clean-edged.
    const float slabRadius = 12.0f * s;
    DrawSoftGlow(canvas_.Get(),
                 D2D1::RectF(box.left + 3.0f * s, box.top + 5.0f * s, box.right - 3.0f * s,
                             box.bottom + 5.0f * s),
                 slabRadius, 7.0f * s,
                 SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, palette.dark ? 0.34f : 0.10f), 4);
    FillGradientRoundRect(
        canvas_.Get(), box, slabRadius,
        Rgba(palette.dark ? 0x2A2C34 : 0xFFFFFF, 1.0f),
        Rgba(palette.dark ? 0x1F2126 : 0xF4F5F8, 1.0f));
    StrokeRoundRect(canvas_.Get(), box, slabRadius,
                    Rgba(palette.dark ? 0xFFFFFF : 0x20232A, palette.dark ? 0.08f : 0.10f), 1.0f);
    DrawLabel(canvas_.Get(), group.title, TextFormat(13.0f * s, 600, 0),
              D2D1::RectF(static_cast<float>(group.header.left),
                          static_cast<float>(group.header.top),
                          static_cast<float>(group.header.right),
                          static_cast<float>(group.header.bottom)),
              SetAlpha(Rgba(palette.text, 1.0f), 0.98f));
  }
  // Hairlines between the rows of a group, inset from the container edges.
  for (size_t i = 0; i + 1 < controls_.size(); ++i) {
    if (i >= rowGroup_.size() || rowGroup_[i] < 0) continue;
    if (rowGroup_[i] != rowGroup_[i + 1]) continue;
    const float y = static_cast<float>(controls_[i].card.bottom);
    const float inset = static_cast<float>(Scale(16, dpi_));
    FillRoundRect(canvas_.Get(),
                  D2D1::RectF(static_cast<float>(controls_[i].card.left) + inset, y,
                              static_cast<float>(controls_[i].card.right) - inset, y + 1.0f),
                  0.0f, Rgba(palette.dark ? 0xFFFFFF : 0x20232A, palette.dark ? 0.06f : 0.07f));
  }

  // Scrolling content is clipped below the page header so rows never draw over it.
  canvas_->PushAxisAlignedClip(
      D2D1::RectF(static_cast<float>(Scale(kContentLeft - 12, dpi_)),
                  static_cast<float>(Scale(kFirstRowTop - 10, dpi_)),
                  static_cast<float>(width - Scale(6, dpi_)), static_cast<float>(height)),
      D2D1_ANTIALIAS_MODE_ALIASED);

  for (size_t i = 0; i < controls_.size(); ++i) {
    const Control& control = controls_[i];
    const bool hovered = static_cast<int>(i) == hoverIndex_;
    const int cardRadius = static_cast<int>(12 * s);

    if (control.kind == Kind::Section) continue;   // the group container draws this header

    if (control.kind == Kind::Info) {
      std::wstringstream stream(control.label);
      std::wstring line;
      int offset = 0;
      while (std::getline(stream, line)) {
        DrawLabel(canvas_.Get(), line, TextFormat(12.5f * s, 400, 0),
                  D2D1::RectF(static_cast<float>(control.card.left),
                              static_cast<float>(control.card.top + offset),
                              static_cast<float>(control.card.right),
                              static_cast<float>(control.card.top + offset + Scale(21, dpi_))),
                  mutedColor);
        offset += Scale(21, dpi_);
      }
      continue;
    }

    const D2D1_RECT_F card =
        D2D1::RectF(static_cast<float>(control.card.left), static_cast<float>(control.card.top),
                    static_cast<float>(control.card.right), static_cast<float>(control.card.bottom));
    const bool inGroup = i < rowGroup_.size() && rowGroup_[i] >= 0;
    if (control.kind == Kind::PagerCard) {
      // The style grid is a flat area, not a card of its own: a frame around all eight designs read
      // as one big line appearing on mouse-over. Every design card draws its own hover instead.
    } else if (inGroup) {
      // Flat row inside a section container: only hover paints, and it paints a tint, not a border.
      if (hovered) {
        FillRoundRect(canvas_.Get(), card, 6.0f * s,
                      Rgba(palette.dark ? 0xFFFFFF : 0x20232A, palette.dark ? 0.04f : 0.04f));
      }
    } else {
      const ColorF cardFill = control.kind == Kind::Button && hovered
                                  ? MixColors(Rgba(palette.surfaceAlt, 1.0f),
                                              Rgba(palette.accent, 1.0f), 0.22f)
                                  : Rgba(palette.surfaceAlt, palette.dark ? 0.92f : 1.0f);
      FillRoundRect(canvas_.Get(), card, static_cast<float>(cardRadius),
                    SetAlpha(cardFill, palette.dark ? 0.96f : 1.0f));
      StrokeRoundRect(canvas_.Get(), card, static_cast<float>(cardRadius),
                      SetAlpha(Rgba(hovered ? palette.accent : palette.border, 1.0f),
                               hovered ? 0.45f : 0.45f),
                      1.0f);
    }

    const float labelLeft = static_cast<float>(control.card.left + Scale(18, dpi_));
    const bool hasHint = !control.hint.empty();

    if (control.kind == Kind::Button) {
      const float iconSize = 21.0f * s;
      const float iconLeft = std::floor(labelLeft);
      const float iconTop = std::floor((card.top + card.bottom) / 2.0f - iconSize / 2.0f);
      DrawGlyph(canvas_.Get(), control.glyph,
                D2D1::RectF(iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize),
                SetAlpha(Rgba(palette.accent, 1.0f), 0.95f), 1.7f * s);
      DrawLabel(canvas_.Get(), control.label, TextFormat(13.5f * s, 600, 0),
                D2D1::RectF(labelLeft + Scale(35, dpi_), card.top,
                            card.right - Scale(18, dpi_), card.bottom),
                SetAlpha(Rgba(palette.text, 1.0f), 0.97f));
      continue;
    }

    // Row labels wrap: the box spans the row minus its hint line, so a second line lands inside the
    // card instead of being cut off at the right edge.
    IDWriteTextFormat* rowLabelFormat = LabelFormat(12.5f, 500);
    const float textK = std::max(1.0f, textScale_);
    const float padY = 7.0f * s * textK;
    const float hintLine = 17.0f * s * textK * static_cast<float>(std::max(1, control.hintLines));
    if (hasHint) {
      Gfx::DrawWrapped(canvas_.Get(), control.label, rowLabelFormat,
                       D2D1::RectF(static_cast<float>(control.labelBox.left), card.top + padY,
                                   static_cast<float>(control.labelBox.right),
                                   card.bottom - padY - hintLine),
                       textColor);
      Gfx::DrawWrapped(canvas_.Get(), control.hint, LabelFormat(10.5f, 400),
                       D2D1::RectF(static_cast<float>(control.labelBox.left),
                                   card.bottom - padY - hintLine,
                                   static_cast<float>(control.labelBox.right),
                                   card.bottom - padY * 0.5f),
                       mutedColor);
    } else {
      Gfx::DrawWrapped(canvas_.Get(), control.label, rowLabelFormat,
                       D2D1::RectF(static_cast<float>(control.labelBox.left),
                                   card.top + Scale(5, dpi_),
                                   static_cast<float>(control.labelBox.right),
                                   card.bottom - Scale(4, dpi_)),
                       textColor);
    }

    const D2D1_RECT_F box =
        D2D1::RectF(static_cast<float>(control.rect.left), static_cast<float>(control.rect.top),
                    static_cast<float>(control.rect.right), static_cast<float>(control.rect.bottom));

    switch (control.kind) {
      case Kind::FontList: {
        // One card per added font, drawn in its own typeface; the active one is outlined, each has a
        // minus button that deletes the file from the data folder.
        const int selected = static_cast<int>(std::lround(control.value));
        DrawLabel(canvas_.Get(), control.label, TextFormat(11.0f * s, 600, 0),
                  D2D1::RectF(static_cast<float>(control.card.left + Scale(16, dpi_)),
                              static_cast<float>(control.card.top + Scale(12, dpi_)),
                              static_cast<float>(control.card.right - Scale(16, dpi_)),
                              static_cast<float>(control.card.top + Scale(30, dpi_))),
                  SetAlpha(Rgba(palette.textMuted, 1.0f), 0.95f));
        for (size_t i = 0; i < control.optionRects.size(); ++i) {
          const RECT& cardRect = control.optionRects[i];
          const D2D1_RECT_F cardBox = D2D1::RectF(static_cast<float>(cardRect.left),
                                                  static_cast<float>(cardRect.top),
                                                  static_cast<float>(cardRect.right),
                                                  static_cast<float>(cardRect.bottom));
          const bool chosen = static_cast<int>(i) == selected;
          FillRoundRect(canvas_.Get(), cardBox, 8.0f * s,
                        SetAlpha(Rgba(palette.hover, 1.0f), chosen ? 0.9f : 0.55f));
          StrokeRoundRect(canvas_.Get(), cardBox, 8.0f * s,
                          SetAlpha(Rgba(chosen ? palette.accent : palette.border, 1.0f),
                                   chosen ? 1.0f : 0.5f),
                          chosen ? 1.6f : 1.0f);
          const std::wstring& family = control.options[i];
          DrawLabel(canvas_.Get(), family,
                    Gfx::FormatFamily(family.c_str(), 12.0f * s, chosen ? 600 : 500, 0),
                    D2D1::RectF(cardBox.left + 10.0f * s, cardBox.top,
                                cardBox.right - 34.0f * s, cardBox.bottom),
                    SetAlpha(Rgba(palette.text, 1.0f), chosen ? 1.0f : 0.9f));
          if (i < control.minusRects.size()) {
            const RECT& minus = control.minusRects[i];
            const D2D1_RECT_F minusBox = D2D1::RectF(
                static_cast<float>(minus.left), static_cast<float>(minus.top),
                static_cast<float>(minus.right), static_cast<float>(minus.bottom));
            FillRoundRect(canvas_.Get(), minusBox, 6.0f * s,
                          SetAlpha(Rgba(palette.danger, 1.0f), 0.18f));
            const float midX = (minusBox.left + minusBox.right) / 2.0f;
            const float midY = (minusBox.top + minusBox.bottom) / 2.0f;
            const float arm = Scale(5, dpi_);
            FillRoundRect(canvas_.Get(),
                          D2D1::RectF(midX - arm, midY - 1.0f, midX + arm, midY + 1.0f), 1.0f,
                          SetAlpha(Rgba(palette.danger, 1.0f), 0.95f));
          }
        }
        break;
      }
      case Kind::PagerCard: {
        // The fifteen designs as a grid: each cell is its own card, the chosen one is outlined in
        // accent, and every card holds a live drawing of that pager (four pages, the third active).
        const int chosen = static_cast<int>(std::lround(control.value));
        POINT cursor{};
        if (debugPointer_) {
          cursor = debugPointerAt_;
        } else {
          GetCursorPos(&cursor);
          ScreenToClient(hwnd_, &cursor);
        }
        for (size_t i = 0; i < control.optionRects.size(); ++i) {
          const RECT& cell = control.optionRects[i];
          const D2D1_RECT_F idleBox = D2D1::RectF(
              static_cast<float>(cell.left), static_cast<float>(cell.top),
              static_cast<float>(cell.right), static_cast<float>(cell.bottom));
          const bool selected = static_cast<int>(i) == chosen;
          // Only the card under the pointer reacts, and only the chosen one keeps a ring for good.
          // An idle card is a flat tint with no outline, so the grid does not read as a wall of
          // boxes with a line drawn around every design.
          const bool hot = PtInRect(&cell, cursor) != 0;
          D2D1_RECT_F cellBox = idleBox;
          if (hot) {
            // The hovered card grows by a hair and lifts off the grid; the chosen card only glows,
            // so its own accent ring never fights the hover ring.
            const float lift = selected ? 0.0f : 2.0f * s;
            cellBox = D2D1::RectF(cellBox.left - lift, cellBox.top - lift, cellBox.right + lift,
                                  cellBox.bottom + lift);
          }
          FillRoundRect(canvas_.Get(), cellBox, 9.0f * s,
                        SetAlpha(Rgba(palette.hover, 1.0f), selected ? 0.8f : hot ? 0.62f : 0.3f));
          if (hot) {
            // A soft accent halo under the card instead of a frame around every design.
            DrawSoftGlow(canvas_.Get(), cellBox, 9.0f * s, 3.0f * s,
                         SetAlpha(Rgba(palette.accent, 1.0f), selected ? 0.14f : 0.22f), 4);
          }
          if (selected) {
            StrokeRoundRect(canvas_.Get(), cellBox, 9.0f * s,
                            SetAlpha(Rgba(palette.accent, 1.0f), 1.0f), 1.6f * s);
          } else if (hot) {
            StrokeRoundRect(canvas_.Get(), cellBox, 9.0f * s,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.6f), 1.1f * s);
          }
          const std::wstring& title = i < control.options.size() ? control.options[i] : L"";
          DrawLabel(canvas_.Get(), title, TextFormat(10.5f * s, selected ? 600 : 500, 0),
                    D2D1::RectF(cellBox.left + 11.0f * s, cellBox.top + 6.0f * s,
                                cellBox.right - (selected ? 26.0f * s : 11.0f * s),
                                cellBox.top + 22.0f * s),
                    SetAlpha(Rgba(palette.text, 1.0f), selected ? 1.0f : 0.85f));
          if (selected) {
            DrawGlyph(canvas_.Get(), Glyph::Check,
                      D2D1::RectF(cellBox.right - 22.0f * s, cellBox.top + 7.0f * s,
                                  cellBox.right - 10.0f * s, cellBox.top + 19.0f * s),
                      SetAlpha(Rgba(palette.accent, 1.0f), 1.0f), 1.6f * s);
          }
          const RECT preview{cell.left + Scale(10, dpi_), cell.top + Scale(24, dpi_),
                             cell.right - Scale(8, dpi_), cell.bottom - Scale(10, dpi_)};
          const std::wstring id = PagerStyleAt(static_cast<int>(i)).id;
          // The beads grow with the cell, never beyond what the card can hold.
          const float cellH = static_cast<float>(cell.bottom - cell.top);
          const float beadScale = std::clamp(1.35f * s * (cellH / (96.0f * s)), 1.15f * s, 2.1f * s);
          // Some designs reach past their slot (a knob, a lens, a glow), so each preview is clipped
          // to the card it belongs to instead of bleeding over its neighbour.
          canvas_->PushAxisAlignedClip(
              D2D1::RectF(static_cast<float>(preview.left), static_cast<float>(preview.top),
                          static_cast<float>(preview.right), static_cast<float>(preview.bottom)),
              D2D1_ANTIALIAS_MODE_ALIASED);
          DrawPager(canvas_.Get(), preview, 3, 1, id, beadScale, palette.dark, false, -1,
                    draft_.pagerColour);
          canvas_->PopAxisAlignedClip();
        }
        break;
      }
      case Kind::Picker: {
        // The closed state: the current value and a chevron.
        const int selected = static_cast<int>(std::lround(control.value));
        const float boxRadius = 10.0f * s;
        const D2D1_RECT_F keyBox = D2D1::RectF(box.left, box.top, box.right, box.bottom);
        // Style C: the field is a soft well pressed into the slab, not a raised key.
        FillRoundRect(canvas_.Get(), keyBox, boxRadius,
                      palette.dark ? Rgba(0x121317, 1.0f) : Rgba(0xE2E4EA, 1.0f));
        // Flat fill only: no catch-light or inner lip, so the field has no line riding on its top.
        if (hovered) {
          StrokeRoundRect(canvas_.Get(), keyBox, boxRadius, SetAlpha(Rgba(palette.accent, 1.0f), 0.55f),
                          1.0f * s);
        }
        std::wstring value =
            (selected >= 0 && selected < static_cast<int>(control.options.size()))
                ? control.options[static_cast<size_t>(selected)]
                : std::wstring();
        // A colour picker reads "Custom colour" plus a chip of the actual colour, never a hex code.
        const bool isColour = !control.optionGlyphs.empty() && !control.optionGlyphs[0].empty() &&
                              control.optionGlyphs[0][0] == L'#';
        float textLeft = box.left + 10.0f * s;
        if (isColour) {
          value = L"Custom colour";
          // The chip reads colourValue, not the palette entry: that is the number the live
          // accent drag updates, so the swatch keeps up while the wheel is still moving.
          const unsigned rgb = control.colourValue & 0xFFFFFF;
          const float side = (box.bottom - box.top) - 12.0f * s;
          const D2D1_RECT_F chip = D2D1::RectF(box.left + 8.0f * s, box.top + 6.0f * s,
                                               box.left + 8.0f * s + side, box.bottom - 6.0f * s);
          FillRoundRect(canvas_.Get(), chip, 4.0f * s, Rgba(rgb, 1.0f));
          StrokeRoundRect(canvas_.Get(), chip, 4.0f * s,
                          SetAlpha(Rgba(palette.border, 1.0f), 0.8f), 1.0f);
          textLeft = chip.right + 9.0f * s;
        }
        DrawLabel(canvas_.Get(), value, TextFormat(12.0f * s, 500, 0),
                  D2D1::RectF(textLeft, box.top, box.right - 22.0f * s, box.bottom),
                  SetAlpha(Rgba(palette.text, 1.0f), 0.92f));
        {
          const float cs = 14.0f * s;
          const float cy = (box.top + box.bottom) / 2.0f;
          DrawGlyph(canvas_.Get(), Glyph::ChevronDown,
                    D2D1::RectF(box.right - 8.0f * s - cs, cy - cs / 2.0f, box.right - 8.0f * s,
                                cy + cs / 2.0f),
                    SetAlpha(Rgba(palette.textMuted, 1.0f), 0.92f), 1.7f * s);
        }
        if (control.hasAddButton) {
          // The + that opens Explorer: a quiet square that lights up under the pointer.
          const RECT& add = control.addRect;
          const D2D1_RECT_F addBox = D2D1::RectF(static_cast<float>(add.left),
                                                 static_cast<float>(add.top),
                                                 static_cast<float>(add.right),
                                                 static_cast<float>(add.bottom));
          POINT pointer{};
          GetCursorPos(&pointer);
          ScreenToClient(hwnd_, &pointer);
          const bool hot = PtInRect(&add, pointer) != FALSE;
          FillRoundRect(canvas_.Get(), addBox, 10.0f * s,
                        palette.dark ? Rgba(0x121317, 1.0f) : Rgba(0xE2E4EA, 1.0f));
          if (hot) {
            StrokeRoundRect(canvas_.Get(), addBox, 10.0f * s,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.8f), 1.0f * s);
          }
          const float midX = (addBox.left + addBox.right) / 2.0f;
          const float midY = (addBox.top + addBox.bottom) / 2.0f;
          const float arm = Scale(6, dpi_);
          const float thick = std::max(1.0f, 1.4f * s);
          FillRoundRect(canvas_.Get(), D2D1::RectF(midX - arm, midY - thick, midX + arm,
                                                   midY + thick), thick,
                        SetAlpha(Rgba(palette.text, 1.0f), 0.95f));
          FillRoundRect(canvas_.Get(), D2D1::RectF(midX - thick, midY - arm, midX + thick,
                                                   midY + arm), thick,
                        SetAlpha(Rgba(palette.text, 1.0f), 0.95f));
        }
        break;
      }
      case Kind::Palette: {
        // Same panel, chips and spectrum as the dropdown: the inline row is the large palette.
        const int selected = static_cast<int>(std::lround(control.value));
        const int panelPad = static_cast<int>(16 * s);
        const D2D1_RECT_F panel = D2D1::RectF(
            static_cast<float>(control.card.left), static_cast<float>(control.card.top),
            static_cast<float>(control.card.right), static_cast<float>(control.card.bottom));
        FillRoundRect(canvas_.Get(), panel, 10.0f * s,
                      Rgba(palette.dark ? 0x27292F : 0xFFFFFF, 0.99f));
        StrokeRoundRect(canvas_.Get(), panel, 10.0f * s,
                        SetAlpha(Rgba(palette.border, 1.0f), 0.85f), 1.0f);
        for (size_t i = 0; i < control.optionRects.size(); ++i) {
          if (i >= control.optionGlyphs.size()) break;
          const unsigned rgb = ColorFromHex(control.optionGlyphs[i]);
          const RECT& cell = control.optionRects[i];
          const D2D1_RECT_F chip = D2D1::RectF(static_cast<float>(cell.left),
                                               static_cast<float>(cell.top),
                                               static_cast<float>(cell.right),
                                               static_cast<float>(cell.bottom));
          const float chipRadius = (chip.right - chip.left) * 0.24f;
          FillRoundRect(canvas_.Get(), chip, chipRadius, Rgba(rgb, 1.0f));
          StrokeRoundRect(canvas_.Get(), chip, chipRadius,
                          SetAlpha(Rgba(palette.border, 1.0f), 0.45f), 1.0f);
          if (static_cast<int>(i) == selected) {
            // The same double ring the dropdown uses, so the two palettes are one control.
            StrokeRoundRect(canvas_.Get(),
                            D2D1::RectF(chip.left - 1.0f * s, chip.top - 1.0f * s,
                                        chip.right + 1.0f * s, chip.bottom + 1.0f * s),
                            chipRadius + 1.0f * s, SetAlpha(Rgba(palette.text, 1.0f), 0.55f), 1.0f);
            StrokeRoundRect(canvas_.Get(),
                            D2D1::RectF(chip.left - 3.0f * s, chip.top - 3.0f * s,
                                        chip.right + 3.0f * s, chip.bottom + 3.0f * s),
                            chipRadius + 3.0f * s, SetAlpha(Rgba(palette.accent, 1.0f), 1.0f),
                            2.0f * s);
          }
          if (static_cast<int>(i) == paletteHover_) {
            PaintChipHover(canvas_.Get(), chip, Rgba(palette.text, 1.0f), s, palette.dark);
          }
        }
        {
          const float top = static_cast<float>(paletteStrip_.top);
          const float bottom = static_cast<float>(paletteStrip_.bottom);
          const float left = static_cast<float>(paletteStrip_.left);
          const float right = static_cast<float>(paletteStrip_.right);
          const int bands = 72;
          for (int i = 0; i < bands; ++i) {
            const float t0 = static_cast<float>(i) / bands;
            const float t1 = static_cast<float>(i + 1) / bands;
            const unsigned rgb = ColorFromHsv(t0, 0.78f, 0.82f);
            FillRoundRect(canvas_.Get(),
                          D2D1::RectF(left, top + (bottom - top) * t0, right,
                                      top + (bottom - top) * t1 + 1.0f),
                          0.0f, Rgba(rgb, 1.0f));
          }
          StrokeRoundRect(canvas_.Get(), D2D1::RectF(left, top, right, bottom), 5.0f * s,
                          SetAlpha(Rgba(palette.border, 1.0f), 0.7f), 1.0f);
        }
        (void)panelPad;
        break;
      }
      case Kind::Segment: {
        // Style C: one recessed track per line; only the chosen option rides on a raised pill, and
        // that pill glides from the old option to the new one over ~170 ms.
        const int selected = static_cast<int>(std::lround(control.value));
        const int count = static_cast<int>(control.optionRects.size());
        const ColorF accent = Rgba(palette.accent, 1.0f);
        const ColorF white{1.0f, 1.0f, 1.0f, 1.0f};
        const ColorF black{0.0f, 0.0f, 0.0f, 1.0f};
        const float accentLum = 0.299f * accent.r + 0.587f * accent.g + 0.114f * accent.b;
        const unsigned onAccent = accentLum > 0.60f ? 0x14151A : 0xFFFFFF;
        const float padY = Scale(4, dpi_);
        struct SegLine {
          float left, top, right, bottom;
        };
        std::vector<SegLine> lines;
        for (const RECT& r : control.optionRects) {
          const float l = static_cast<float>(r.left) - padY;
          const float t = static_cast<float>(r.top) - padY;
          const float rr = static_cast<float>(r.right) + padY;
          const float b = static_cast<float>(r.bottom) + padY;
          if (!lines.empty() && std::fabs(lines.back().top - t) < 0.5f) {
            lines.back().left = std::min(lines.back().left, l);
            lines.back().right = std::max(lines.back().right, rr);
          } else {
            lines.push_back(SegLine{l, t, rr, b});
          }
        }
        const ColorF wellInk = palette.dark ? Rgba(0x121317, 1.0f) : Rgba(0xE2E4EA, 1.0f);
        for (const SegLine& line : lines) {
          const float rad = (line.bottom - line.top) / 2.0f;
          FillRoundRect(canvas_.Get(), D2D1::RectF(line.left, line.top, line.right, line.bottom), rad,
                        wellInk);
        }

        // The pill: target rect, eased from the previous option while the slide runs.
        if (selected >= 0 && selected < count) {
          const RECT& target = control.optionRects[static_cast<size_t>(selected)];
          float l = static_cast<float>(target.left), t0 = static_cast<float>(target.top);
          float r = static_cast<float>(target.right), b = static_cast<float>(target.bottom);
          const int self = static_cast<int>(i);
          if (segAnimIndex_ == self && segAnimFrom_.right > segAnimFrom_.left) {
            float k = static_cast<float>(GetTickCount() - segAnimStart_) / 170.0f;
            k = std::clamp(k, 0.0f, 1.0f);
            k = k * k * (3.0f - 2.0f * k);
            l = static_cast<float>(segAnimFrom_.left) + (l - segAnimFrom_.left) * k;
            t0 = static_cast<float>(segAnimFrom_.top) + (t0 - segAnimFrom_.top) * k;
            r = static_cast<float>(segAnimFrom_.right) + (r - segAnimFrom_.right) * k;
            b = static_cast<float>(segAnimFrom_.bottom) + (b - segAnimFrom_.bottom) * k;
          }
          const D2D1_RECT_F pill = D2D1::RectF(l, t0, r, b);
          const float rad = (pill.bottom - pill.top) / 2.0f;
          DrawSoftGlow(canvas_.Get(),
                       D2D1::RectF(pill.left + 1.5f * s, pill.top + 2.5f * s, pill.right - 1.5f * s,
                                   pill.bottom + 2.0f * s),
                       rad, 3.5f * s, SetAlpha(black, palette.dark ? 0.5f : 0.22f), 4);
          FillGradientRoundRect(canvas_.Get(), pill, rad,
                                SetAlpha(MixColors(accent, white, 0.28f), 1.0f), accent);
          StrokeRoundRect(canvas_.Get(), pill, rad, SetAlpha(accent, 0.85f), 1.0f * s);
        }

        for (int option = 0; option < count; ++option) {
          const RECT& pr = control.optionRects[static_cast<size_t>(option)];
          const D2D1_RECT_F pbox = D2D1::RectF(static_cast<float>(pr.left), static_cast<float>(pr.top),
                                               static_cast<float>(pr.right), static_cast<float>(pr.bottom));
          const bool chosen = option == selected;
          DrawLabel(canvas_.Get(), control.options[static_cast<size_t>(option)],
                    TextFormat(12.5f * s, chosen ? 600 : 500, 1), pbox,
                    SetAlpha(Rgba(chosen ? onAccent : palette.text, 1.0f), chosen ? 1.0f : 0.86f));
        }
        break;
      }
      case Kind::CommandBar: {
        // Four chips in the same order the bar uses; dragging one onto another swaps them.
        // Same glyphs the shutter's own command cards use, so both surfaces read as one design.
        static const struct {
          const wchar_t* name;
          const wchar_t* glyph;
        } kChips[] = {{L"Add", L"\uE710"},
                      {L"Refresh", L"\uE72C"},
                      {L"Settings", L"\uE713"},
                      {L"Exit", L"\uE7E8"}};
        std::wstring order = draft_.launcherActionsOrder;
        std::vector<std::wstring> tokens;
        size_t start = 0;
        while (start <= order.size()) {
          const size_t comma = order.find(L',', start);
          tokens.push_back(order.substr(start, comma == std::wstring::npos ? std::wstring::npos
                                                                          : comma - start));
          if (comma == std::wstring::npos) break;
          start = comma + 1;
        }
        auto drawChip = [&](int i) {
          const std::wstring& token = i < static_cast<int>(tokens.size()) ? tokens[i] : L"";
          const wchar_t* glyph = nullptr;
          for (const auto& chip : kChips) {
            if (token == chip.name) glyph = chip.glyph;
          }
          const D2D1_RECT_F chip =
              D2D1::RectF(static_cast<float>(ChipRect(i).left),
                          static_cast<float>(ChipRect(i).top),
                          static_cast<float>(ChipRect(i).right),
                          static_cast<float>(ChipRect(i).bottom));
          const bool active = chipDrag_ == i || chipHover_ == i;
          if (chipDrag_ == i) {
            // A soft shadow under the moving chip: it reads as lifted, not painted on.
            DrawSoftGlow(canvas_.Get(), chip, 9.0f * s, 6.0f * s,
                         SetAlpha(ColorF{0, 0, 0, 1}, 0.45f), 4);
          }
          FillRoundRect(canvas_.Get(), chip, 9.0f * s,
                        SetAlpha(Rgba(palette.hover, 1.0f), active ? 0.95f : 0.5f));
          if (active) {
            StrokeRoundRect(canvas_.Get(), chip, 9.0f * s,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.9f), 1.0f);
          }
          const float iconSide = 15.0f * s;
          IDWriteTextFormat* chipIcon = Gfx::FormatFamily(L"Segoe Fluent Icons", iconSide, 400, 1);
          if (chipIcon == nullptr) {
            chipIcon = Gfx::FormatFamily(L"Segoe MDL2 Assets", iconSide, 400, 1);
          }
          if (chipIcon != nullptr && glyph != nullptr) {
            DrawLabel(canvas_.Get(), glyph, chipIcon,
                      D2D1::RectF(chip.left + 8.0f * s, chip.top,
                                  chip.left + 8.0f * s + iconSide + 2.0f * s, chip.bottom),
                      SetAlpha(Rgba(palette.textMuted, 1.0f), 0.95f));
          }
          DrawLabel(canvas_.Get(), token, TextFormat(12.5f * s, 500, 0),
                    D2D1::RectF(chip.left + 32.0f * s, chip.top, chip.right - 6.0f * s, chip.bottom),
                    SetAlpha(Rgba(palette.text, 1.0f), 0.95f));
        };
        // The chip in hand is painted last, so it passes over the one it is about to swap with.
        for (int i = 0; i < 4; ++i) {
          if (i != chipDrag_) drawChip(i);
        }
        if (chipDrag_ >= 0) drawChip(chipDrag_);
        break;
      }
      case Kind::AppList: {
        const int rowH = control.rowHeight;
        const int rows = static_cast<int>(control.options.size());
        const int selected = static_cast<int>(control.value);
        const bool holding = dragRowPending_ && dragRow_ >= 0;

        // One row at `top`. In hand it is lifted off the list (shadow, solid plate and the accent
        // rim - the same look as a screen row being dragged); at rest it sits on its slot.
        const auto drawRow = [&](int i, float top, bool inHand) {
          const float bottom = top + static_cast<float>(rowH);
          const D2D1_RECT_F row = D2D1::RectF(static_cast<float>(control.list.left), top + 2.0f * s,
                                              static_cast<float>(control.list.right),
                                              bottom - 2.0f * s);
          if (inHand) {
            DrawSoftGlow(canvas_.Get(),
                         D2D1::RectF(row.left + 3.0f * s, row.top + 4.0f * s, row.right,
                                     row.bottom + 6.0f * s),
                         8.0f * s, 7.0f * s,
                         SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, palette.dark ? 0.45f : 0.16f), 4);
            FillRoundRect(canvas_.Get(), row, 8.0f * s,
                          Rgba(palette.dark ? 0x33363F : 0xFFFFFF, 1.0f));
            StrokeRoundRect(canvas_.Get(), row, 8.0f * s,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.65f), 1.4f);
          } else {
            const bool hovered = hoverListRow_ == i;
            if (i == selected || hovered) {
              FillRoundRect(canvas_.Get(), row, 8.0f * s,
                            SetAlpha(Rgba(palette.hover, 1.0f), i == selected ? 0.9f : 0.55f));
            }
          }

          const float iconSize = rowH - 8.0f * s;
          const float iconTop = (row.top + row.bottom) / 2.0f - iconSize / 2.0f;
          const float iconLeft = row.left + 8.0f * s;
          const std::wstring path = i < static_cast<int>(control.paths.size())
                                        ? control.paths[static_cast<size_t>(i)]
                                        : std::wstring();
          const int iconIndex = i < static_cast<int>(control.iconIndexes.size())
                                    ? control.iconIndexes[static_cast<size_t>(i)]
                                    : 0;
          ID2D1Bitmap* icon = ListIcon(path, iconIndex, static_cast<int>(iconSize));
          if (icon != nullptr) {
            canvas_->DrawBitmap(
                icon, D2D1::RectF(iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize), 1.0f,
                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
          } else {
            FillRoundRect(canvas_.Get(),
                          D2D1::RectF(iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize),
                          3.0f * s, SetAlpha(Rgba(palette.textMuted, 1.0f), 0.25f));
          }

          const float textLeft = iconLeft + iconSize + 10.0f * s;
          // The badge is laid out on the resting slot, so it travels with the row.
          const RECT rest = EntryPageBadgeRect(control, i);
          const float drift = top - static_cast<float>(control.list.top + i * rowH);
          const RECT badge{rest.left, rest.top + static_cast<int>(std::lround(drift)), rest.right,
                           rest.bottom + static_cast<int>(std::lround(drift))};
          DrawLabelEllipsized(canvas_.Get(), control.options[static_cast<size_t>(i)],
                              TextFormat(13.0f * s, 500, 0),
                              D2D1::RectF(textLeft, row.top,
                                          static_cast<float>(badge.left) - 6.0f * s, row.bottom),
                              SetAlpha(Rgba(palette.text, 1.0f), 0.95f));

          // The screen badge: a glass pill with the number of the screen the entry lives on.
          // Clicking it moves the entry along, so a list can be split across screens here.
          if (i < static_cast<int>(control.pages.size())) {
            const int page = control.pages[static_cast<size_t>(i)];
            const bool badgeHover = !inHand && hoverListRow_ == i && hoverBadge_;
            const D2D1_RECT_F pill =
                D2D1::RectF(static_cast<float>(badge.left), static_cast<float>(badge.top),
                            static_cast<float>(badge.right), static_cast<float>(badge.bottom));
            FillRoundRect(canvas_.Get(), pill, 7.0f * s,
                          SetAlpha(Rgba(palette.accent, 1.0f), badgeHover ? 0.42f : 0.22f));
            const std::wstring number = std::to_wstring(page + 1);
            IDWriteTextFormat* format = TextFormat(11.0f * s, 600, 0);
            const D2D1_SIZE_F size = MeasureLabel(canvas_.Get(), number, format);
            const float boxW = pill.right - pill.left;
            const float boxH = pill.bottom - pill.top;
            DrawLabel(canvas_.Get(), number, format,
                      D2D1::RectF(pill.left + (boxW - size.width) / 2.0f,
                                  pill.top + (boxH - size.height) / 2.0f, pill.right, pill.bottom),
                      SetAlpha(Rgba(palette.text, 1.0f), 0.92f));
          }

          const float crossX = row.right - 16.0f * s;
          const float crossY = (row.top + row.bottom) / 2.0f;
          const float arm = 4.0f * s;
          ComPtr<ID2D1SolidColorBrush> cross;
          if (SUCCEEDED(canvas_->CreateSolidColorBrush(
                  D2D1::ColorF(static_cast<float>((palette.textMuted >> 16) & 0xFF) / 255.0f,
                               static_cast<float>((palette.textMuted >> 8) & 0xFF) / 255.0f,
                               static_cast<float>(palette.textMuted & 0xFF) / 255.0f, 0.9f),
                  &cross))) {
            canvas_->DrawLine(D2D1::Point2F(crossX - arm, crossY - arm),
                              D2D1::Point2F(crossX + arm, crossY + arm), cross.Get(), 1.4f * s);
            canvas_->DrawLine(D2D1::Point2F(crossX - arm, crossY + arm),
                              D2D1::Point2F(crossX + arm, crossY - arm), cross.Get(), 1.4f * s);
          }
        };

        // Rows at rest first (they step aside on the eased shift), the row in hand last so it
        // rides over the ones it passes.
        for (int i = 0; i < rows; ++i) {
          if (holding && i == dragRow_) continue;
          const float shift = i < static_cast<int>(appShift_.size())
                                  ? appShift_[static_cast<size_t>(i)] * static_cast<float>(rowH)
                                  : 0.0f;
          drawRow(i, static_cast<float>(control.list.top + i * rowH) + shift, false);
        }
        if (holding && dragRow_ < rows) {
          const float shift = dragRow_ < static_cast<int>(appShift_.size())
                                  ? appShift_[static_cast<size_t>(dragRow_)] *
                                        static_cast<float>(rowH)
                                  : 0.0f;
          drawRow(dragRow_,
                  static_cast<float>(control.list.top + dragRow_ * rowH) + shift +
                      static_cast<float>(dragRowDelta_),
                  true);
        }
        break;
      }
      case Kind::ScreenList: {
        const int rowH = control.rowHeight;
        const int rows = static_cast<int>(control.options.size());
        const int selected = static_cast<int>(std::lround(control.value));
        const bool holding = screenDragPending_ && screenDrag_ >= 0;

        // The + on the caption line: adds a screen, up to nine. Lit on hover; greyed at the limit.
        {
          const bool room = rows < 9;
          const bool lit = room && hoverScreenPlus_;
          const D2D1_RECT_F box = D2D1::RectF(
              static_cast<float>(control.addRect.left), static_cast<float>(control.addRect.top),
              static_cast<float>(control.addRect.right), static_cast<float>(control.addRect.bottom));
          FillRoundRect(canvas_.Get(), box, 7.0f * s,
                        SetAlpha(Rgba(lit ? palette.accent : palette.hover, 1.0f),
                                 lit ? 0.9f : (room ? 0.42f : 0.16f)));
          const float cx = (box.left + box.right) / 2.0f;
          const float cy = (box.top + box.bottom) / 2.0f;
          const float arm = Scale(5, dpi_);
          const ColorF ink = SetAlpha(Rgba(lit ? 0xFFFFFF : palette.text, 1.0f),
                                      room ? 0.95f : 0.45f);
          FillRoundRect(canvas_.Get(),
                        D2D1::RectF(cx - arm, cy - 1.0f * s, cx + arm, cy + 1.0f * s), 1.0f, ink);
          FillRoundRect(canvas_.Get(),
                        D2D1::RectF(cx - 1.0f * s, cy - arm, cx + 1.0f * s, cy + arm), 1.0f, ink);
        }

        for (int i = 0; i < rows; ++i) {
          // The row in hand follows the pointer; the rows it passes step aside with an ease, so
          // the list glides instead of jumping slot by slot.
          float shift = i < static_cast<int>(screenShift_.size())
                            ? screenShift_[static_cast<size_t>(i)] * static_cast<float>(rowH)
                            : 0.0f;
          const bool inHand = holding && i == screenDrag_;
          if (inHand) shift += static_cast<float>(screenDragDelta_);
          const float top = static_cast<float>(control.list.top + i * rowH) + shift;
          const D2D1_RECT_F row = D2D1::RectF(
              static_cast<float>(control.list.left), top + 2.0f * s,
              static_cast<float>(control.list.right), top + static_cast<float>(rowH) - 2.0f * s);
          if (inHand) {
            // Lifted: a soft shadow underneath says the row is off the list and in the hand.
            DrawSoftGlow(canvas_.Get(),
                         D2D1::RectF(row.left + 3.0f * s, row.top + 4.0f * s, row.right,
                                     row.bottom + 6.0f * s),
                         8.0f * s, 7.0f * s,
                         SetAlpha(ColorF{0.0f, 0.0f, 0.0f, 1.0f}, palette.dark ? 0.45f : 0.16f),
                         4);
            FillRoundRect(canvas_.Get(), row, 8.0f * s,
                          Rgba(palette.dark ? 0x33363F : 0xFFFFFF, 1.0f));
            StrokeRoundRect(canvas_.Get(), row, 8.0f * s,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.65f), 1.4f);
          } else if (i == selected) {
            FillRoundRect(canvas_.Get(), row, 8.0f * s,
                          SetAlpha(Rgba(palette.accent, 1.0f), 0.22f));
          } else if (hoverScreenRow_ == i) {
            FillRoundRect(canvas_.Get(), row, 8.0f * s,
                          SetAlpha(Rgba(palette.hover, 1.0f), 0.55f));
          }
          // A bead in front of the name: the screen being managed wears the pager's own dot.
          const float midY = (row.top + row.bottom) / 2.0f;
          const float dotX = row.left + Scale(17, dpi_);
          const float dot = Scale(4, dpi_);
          FillRoundRect(canvas_.Get(),
                        D2D1::RectF(dotX - dot, midY - dot, dotX + dot, midY + dot), dot,
                        SetAlpha(Rgba(palette.accent, 1.0f), i == selected ? 1.0f : 0.35f));

          const RECT fixed = i < static_cast<int>(control.minusRects.size())
                                 ? control.minusRects[static_cast<size_t>(i)]
                                 : RECT{0, 0, 0, 0};
          const int minusShift = static_cast<int>(std::lround(shift));
          const RECT minus{fixed.left, fixed.top + minusShift, fixed.right,
                           fixed.bottom + minusShift};
          const bool hasMinus = fixed.right > fixed.left;
          if (hasMinus) {
            // The minus removes the screen; the Hover state fills it red so the action is plain.
            const bool lit = hoverScreenRow_ == i && hoverScreenMinus_ && !inHand;
            const D2D1_RECT_F box = D2D1::RectF(
                static_cast<float>(minus.left), static_cast<float>(minus.top),
                static_cast<float>(minus.right), static_cast<float>(minus.bottom));
            FillRoundRect(canvas_.Get(), box, 6.0f * s,
                          SetAlpha(Rgba(palette.danger, 1.0f), lit ? 0.42f : 0.18f));
            const float midX = (box.left + box.right) / 2.0f;
            const float arm = Scale(5, dpi_);
            FillRoundRect(canvas_.Get(),
                          D2D1::RectF(midX - arm, (box.top + box.bottom) / 2.0f - 1.0f * s,
                                      midX + arm, (box.top + box.bottom) / 2.0f + 1.0f * s),
                          1.0f, SetAlpha(Rgba(palette.danger, 1.0f), 0.95f));
          }

          const int held = i < static_cast<int>(control.pages.size())
                               ? control.pages[static_cast<size_t>(i)]
                               : 0;
          const std::wstring count =
              held == 1 ? L"1 application" : std::to_wstring(held) + L" applications";
          IDWriteTextFormat* countFormat = TextFormat(11.5f * s, 500, 0);
          const D2D1_SIZE_F countSize = MeasureLabel(canvas_.Get(), count, countFormat);
          const float countRight = hasMinus ? static_cast<float>(minus.left) - 10.0f * s
                                            : row.right - 12.0f * s;
          DrawLabel(canvas_.Get(), count, countFormat,
                    D2D1::RectF(countRight - countSize.width, row.top, countRight, row.bottom),
                    SetAlpha(Rgba(palette.textMuted, 1.0f), 0.95f));
          DrawLabelEllipsized(canvas_.Get(), control.options[static_cast<size_t>(i)],
                              TextFormat(13.0f * s, i == selected ? 600 : 500, 0),
                              D2D1::RectF(dotX + dot + 10.0f * s, row.top,
                                          countRight - countSize.width - 12.0f * s, row.bottom),
                              SetAlpha(Rgba(palette.text, 1.0f), i == selected ? 1.0f : 0.9f));
        }
        break;
      }
      case Kind::Toggle: {
        const float pillWidth = 46.0f * s * std::max(1.0f, textScale_);
        const float pillHeight = 26.0f * s * std::max(1.0f, textScale_);
        const float pillLeft = static_cast<float>(control.card.right - Scale(18, dpi_)) - pillWidth;
        const float pillTop = (card.top + card.bottom) / 2.0f - pillHeight / 2.0f;
        const D2D1_RECT_F pill =
            D2D1::RectF(pillLeft, pillTop, pillLeft + pillWidth, pillTop + pillHeight);
        const bool on = control.value > 0.5;
        FillRoundRect(canvas_.Get(), pill, pillHeight / 2.0f,
                      on ? SetAlpha(Rgba(palette.accent, 1.0f), 0.98f)
                         : SetAlpha(Rgba(palette.textMuted, 1.0f), 0.35f));
        const float knobRadius = pillHeight / 2.0f - 3.0f * s;
        const float knobX =
            on ? pill.right - knobRadius - 3.0f * s : pill.left + knobRadius + 3.0f * s;
        const float knobY = pillTop + pillHeight / 2.0f;
        ComPtr<ID2D1SolidColorBrush> brush;
        if (SUCCEEDED(canvas_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush))) {
          canvas_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, knobY), knobRadius, knobRadius),
                               brush.Get());
        }
        break;
      }
      case Kind::Stepper: {
        {
          const float keyRadius = 10.0f * s;
          FillRoundRect(canvas_.Get(), box, keyRadius,
                        palette.dark ? Rgba(0x121317, 1.0f) : Rgba(0xE2E4EA, 1.0f));
          if (hovered) {
            StrokeRoundRect(canvas_.Get(), box, keyRadius,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.55f), 1.0f * s);
          }
        }
        const float glyph = 14.0f * s;
        const float padX = 12.0f * s;
        const float centerY = (box.top + box.bottom) / 2.0f;
        DrawGlyph(canvas_.Get(), Glyph::Minus,
                  D2D1::RectF(box.left + padX, centerY - glyph / 2, box.left + padX + glyph,
                              centerY + glyph / 2),
                  mutedColor, 1.7f * s);
        DrawGlyph(canvas_.Get(), Glyph::Plus,
                  D2D1::RectF(box.right - padX - glyph, centerY - glyph / 2, box.right - padX,
                              centerY + glyph / 2),
                  mutedColor, 1.7f * s);
        DrawLabel(canvas_.Get(), FormatNumber(static_cast<int>(std::lround(control.value))),
                  TextFormat(13.0f * s, 600, 1),
                  D2D1::RectF(box.left + padX + glyph + 4.0f * s, box.top,
                              box.right - padX - glyph - 4.0f * s, box.bottom),
                  textColor);
        break;
      }
      case Kind::Cycle: {
        {
          const float keyRadius = 10.0f * s;
          FillRoundRect(canvas_.Get(), box, keyRadius,
                        palette.dark ? Rgba(0x121317, 1.0f) : Rgba(0xE2E4EA, 1.0f));
          if (hovered) {
            StrokeRoundRect(canvas_.Get(), box, keyRadius,
                            SetAlpha(Rgba(palette.accent, 1.0f), 0.55f), 1.0f * s);
          }
        }
        const size_t index = static_cast<size_t>(
            std::min<double>(control.maxValue, std::max(0.0, control.value)));
        const std::wstring label =
            control.options.empty()
                ? L""
                : control.options[std::min(index, control.options.size() - 1)];
        DrawLabel(canvas_.Get(), label, TextFormat(13.0f * s, 500, 0),
                  D2D1::RectF(box.left + 14.0f * s, box.top, box.right - 34.0f * s, box.bottom),
                  textColor);
        const float chevron = 14.0f * s;
        DrawGlyph(canvas_.Get(), Glyph::ChevronDown,
                  D2D1::RectF(box.right - 10.0f * s - chevron,
                              (box.top + box.bottom) / 2.0f - chevron / 2,
                              box.right - 10.0f * s,
                              (box.top + box.bottom) / 2.0f + chevron / 2),
                  mutedColor, 1.7f * s);
        break;
      }
      case Kind::Slider: {
        // Style C: a thin recessed rail, an accent-gradient fill, a small white knob ringed in the
        // accent, and the value inside a quiet accent-tinted badge.
        const float valueWidth = 56.0f * s;
        const float knobRadius = 8.0f * s;
        // The rail ends a knob-radius short of the value badge plus a gap of air, so the knob at
        // either end of its travel clears the badge instead of sitting flush against it.
        const float badgeGap = 8.0f * s;
        const float trackLeft = box.left + 8.0f * s;
        const float trackRight = box.right - valueWidth - knobRadius - badgeGap;
        const float centerY = (box.top + box.bottom) / 2.0f;
        const float trackHeight = 6.0f * s;
        const double span = control.maxValue - control.minValue;
        const float fraction =
            span <= 0 ? 0.0f
                      : static_cast<float>((control.value - control.minValue) / span);
        const D2D1_RECT_F rail = D2D1::RectF(trackLeft, centerY - trackHeight / 2.0f, trackRight,
                                             centerY + trackHeight / 2.0f);
        FillRoundRect(canvas_.Get(), rail, trackHeight / 2.0f,
                      palette.dark ? Rgba(0x121317, 1.0f) : Rgba(0xE2E4EA, 1.0f));
        const float filledRight = trackLeft + (trackRight - trackLeft) * fraction;
        if (filledRight > trackLeft + 1.0f) {
          const ColorF accent = Rgba(palette.accent, 1.0f);
          FillGradientRoundRect(canvas_.Get(),
                                D2D1::RectF(trackLeft, rail.top, filledRight, rail.bottom),
                                trackHeight / 2.0f, SetAlpha(accent, 0.50f), accent, true);
        }
        // Soft halo + contact shadow, then the white knob with its accent ring.
        DrawSoftGlow(canvas_.Get(),
                     D2D1::RectF(filledRight - knobRadius, centerY - knobRadius + 1.0f * s,
                                 filledRight + knobRadius, centerY + knobRadius + 1.0f * s),
                     knobRadius, 3.0f * s, SetAlpha(Rgba(palette.accent, 1.0f), 0.30f), 3);
        ComPtr<ID2D1SolidColorBrush> shade;
        if (SUCCEEDED(canvas_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.35f), &shade))) {
          canvas_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(filledRight, centerY + 1.5f * s),
                                             knobRadius, knobRadius),
                               shade.Get());
        }
        ComPtr<ID2D1SolidColorBrush> knob;
        if (SUCCEEDED(canvas_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &knob))) {
          canvas_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(filledRight, centerY), knobRadius,
                                             knobRadius),
                               knob.Get());
        }
        StrokeRoundRect(canvas_.Get(),
                        D2D1::RectF(filledRight - knobRadius, centerY - knobRadius,
                                    filledRight + knobRadius, centerY + knobRadius),
                        knobRadius, SetAlpha(Rgba(palette.accent, 1.0f), 0.95f), 1.6f * s);
        std::wstring valueText = (control.maxValue <= 1.01 && control.minValue >= -0.01)
                                     ? FormatPercent(control.value)
                                     : FormatNumber(static_cast<int>(std::lround(control.value)));
        const float badgeHeight = 26.0f * s;
        const D2D1_RECT_F badge = D2D1::RectF(box.right - valueWidth, centerY - badgeHeight / 2.0f,
                                              box.right, centerY + badgeHeight / 2.0f);
        FillRoundRect(canvas_.Get(), badge, 8.0f * s,
                      SetAlpha(Rgba(palette.accent, 1.0f), 0.17f));
        StrokeRoundRect(canvas_.Get(), badge, 8.0f * s, SetAlpha(Rgba(0xFFFFFF, 1.0f), 0.10f),
                        1.0f * s);
        DrawLabel(canvas_.Get(), valueText, TextFormat(12.0f * s, 600, 1), badge,
                  SetAlpha(Rgba(palette.text, 1.0f), 0.96f));
        break;
      }
      default:
        break;
    }
  }

  canvas_->PopAxisAlignedClip();

  // Slim scroll indicator, only when the page is taller than the window.
  if (maxScroll_ > 0) {
    const float trackTop = static_cast<float>(Scale(kFirstRowTop, dpi_));
    const float trackBottom = static_cast<float>(height) - 16.0f * s;
    const float visible = static_cast<float>(viewportHeight_) /
                          static_cast<float>(std::max(1, contentHeight_ - Scale(kFirstRowTop, dpi_)));
    const float thumbHeight = std::max(28.0f * s, (trackBottom - trackTop) * visible);
    const float travel = (trackBottom - trackTop) - thumbHeight;
    const float position =
        travel * (static_cast<float>(scroll_) / static_cast<float>(std::max(1, maxScroll_)));
    const float x = static_cast<float>(width) - 8.0f * s;
    FillRoundRect(canvas_.Get(),
                  D2D1::RectF(x, trackTop + position, x + 4.0f * s,
                              trackTop + position + thumbHeight),
                  2.0f * s, SetAlpha(Rgba(palette.textMuted, 1.0f), 0.55f));
  }

  // The flyout belongs to this frame: it must be drawn between BeginDraw and EndDraw. Painting it
  // after EndDraw (which is where it used to be) made every frame with a picker open draw outside the
  // draw cycle, and the whole page came out scrambled.
  canvas_->SetTransform(D2D1::Matrix3x2F::Identity());
  PaintPickerFlyout(canvas_.Get(), s);

  const HRESULT hr = canvas_->EndDraw();
  if (FAILED(hr) && logger_ != nullptr) {
    logger_(L"Paint: EndDraw failed 0x" + std::to_wstring(static_cast<unsigned long>(hr)) +
            L" with picker " + std::to_wstring(openPicker_) + L".");
  }
  if (hr == D2DERR_RECREATE_TARGET) canvas_.Reset();
}

// Renders the current frame into a PNG. Used by --snapshot so the settings window can be inspected
// from a file: PrintWindow on an occluded window can come back without the layers drawn later in
// the frame (the picker flyout), which made visual checks unreliable.
std::wstring SettingsWindow::DebugWheel(int x, int y, int notches) {
  if (hwnd_ == nullptr) return L"no window";
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
  POINT screen{x, y};
  ClientToScreen(hwnd_, &screen);
  const int before = scroll_;
  const int steps = std::abs(notches);
  for (int i = 0; i < steps; ++i) {
    SendMessageW(hwnd_, WM_MOUSEWHEEL, MAKEWPARAM(0, notches > 0 ? WHEEL_DELTA : -WHEEL_DELTA),
                 MAKELPARAM(screen.x, screen.y));
  }
  UpdateWindow(hwnd_);
  return L"wheel " + std::to_wstring(notches) + L" at " + std::to_wstring(x) + L"," +
         std::to_wstring(y) + L": scroll " + std::to_wstring(before) + L" -> " +
         std::to_wstring(scroll_) + L" of " + std::to_wstring(maxScroll_) + L".";
}

std::wstring SettingsWindow::DebugDrag(int x1, int y1, int x2, int y2) {
  if (hwnd_ == nullptr) return L"no window";
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(x1, y1));
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x1, y1));
  const int steps = 8;
  for (int step = 1; step <= steps; ++step) {
    const int x = x1 + (x2 - x1) * step / steps;
    const int y = y1 + (y2 - y1) * step / steps;
    SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y));
  }
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(x2, y2));
  MSG msg{};
  for (int guard = 0; guard < 64 && PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE); ++guard) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  Sleep(120);   // the drag commit is posted, not sent
  MSG later{};
  for (int guard = 0; guard < 64 && PeekMessageW(&later, hwnd_, 0, 0, PM_REMOVE); ++guard) {
    TranslateMessage(&later);
    DispatchMessageW(&later);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  return L"dragged " + std::to_wstring(x1) + L"," + std::to_wstring(y1) + L" -> " +
         std::to_wstring(x2) + L"," + std::to_wstring(y2) + L".";
}

std::wstring SettingsWindow::DebugDragCancel(int x1, int y1, int x2, int y2) {
  if (hwnd_ == nullptr) return L"no window";
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(x1, y1));
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x1, y1));
  for (int step = 1; step <= 4; ++step) {
    SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM(x1 + (x2 - x1) * step / 4, y1 + (y2 - y1) * step / 4));
  }
  const bool heldBefore = dragRowPending_;
  // Another window grabs the mouse: this is what Windows sends the losing window.
  SendMessageW(hwnd_, WM_CAPTURECHANGED, 0, 0);
  const bool heldAfter = dragRowPending_;
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(x2, y2));
  MSG msg{};
  for (int guard = 0; guard < 64 && PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE); ++guard) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  return L"drag cancel " + std::to_wstring(x1) + L"," + std::to_wstring(y1) + L" -> " +
         std::to_wstring(x2) + L"," + std::to_wstring(y2) + L", held " +
         (heldBefore ? L"yes" : L"no") + L" -> " + (heldAfter ? L"yes" : L"no") + L".";
}

std::wstring SettingsWindow::DebugClick(int x, int y) {
  if (hwnd_ == nullptr) return L"no window";
  const LPARAM at = MAKELPARAM(x, y);
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, at);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, at);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, at);
  // The window queues its own work (commit messages, repaints); drain it so the caller sees the
  // result of the click rather than the state before it.
  MSG msg{};
  for (int guard = 0; guard < 64 && PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE); ++guard) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  std::wstring chosen;
  for (const Control& c : controls_) {
    if (c.kind != Kind::PagerCard) continue;
    const size_t index = static_cast<size_t>(std::lround(c.value));
    chosen = L", pager chosen " +
             std::to_wstring(index) + L" \"" +
             (index < c.options.size() ? c.options[index] : L"?") + L"\"";
  }
  return L"clicked " + std::to_wstring(x) + L"," + std::to_wstring(y) + L", picker open " +
         std::to_wstring(openPicker_) + chosen + L".";
}

std::wstring SettingsWindow::DebugDumpPage() {
  if (logger_ == nullptr) return L"no logger";
  static const wchar_t* kKindNames[] = {L"Toggle",  L"Stepper", L"Cycle",    L"Slider", L"Button",
                                       L"Info",     L"Section", L"AppList",  L"CmdBar", L"Segment",
                                       L"Picker",   L"Palette", L"FontList", L"PagerCard"};
  logger_(L"Dump: page " + std::to_wstring(page_) + L" \"" + kPageNames[page_] + L"\", " +
          std::to_wstring(controls_.size()) + L" controls, content " +
          std::to_wstring(contentHeight_) + L", viewport " + std::to_wstring(viewportHeight_) +
          L", maxScroll " + std::to_wstring(maxScroll_) + L", scroll " + std::to_wstring(scroll_) +
          L", pickerScroll " + std::to_wstring(pickerScroll_));
  for (size_t i = 0; i < controls_.size(); ++i) {
    const Control& c = controls_[i];
    const int kindIndex = std::clamp(static_cast<int>(c.kind), 0, 13);
    std::wstring line = L"Dump: [" + std::to_wstring(i) + L"] " + kKindNames[kindIndex] + L" \"" +
                        c.label + L"\" card " + std::to_wstring(c.card.left) + L"," +
                        std::to_wstring(c.card.top) + L" " +
                        std::to_wstring(c.card.right - c.card.left) + L"x" +
                        std::to_wstring(c.card.bottom - c.card.top) + L" rect " +
                        std::to_wstring(c.rect.left) + L"," + std::to_wstring(c.rect.top) + L" " +
                        std::to_wstring(c.rect.right - c.rect.left) + L"x" +
                        std::to_wstring(c.rect.bottom - c.rect.top) + L" value " +
                        std::to_wstring(static_cast<int>(std::lround(c.value))) + L" [" +
                        std::to_wstring(static_cast<int>(std::lround(c.minValue))) + L".." +
                        std::to_wstring(static_cast<int>(std::lround(c.maxValue))) + L"] options " +
                        std::to_wstring(c.options.size());
    if (!c.hint.empty()) line += L" hintlen " + std::to_wstring(c.hint.size());
    if (c.kind == Kind::Picker) line += L" open " + std::to_wstring(openPicker_ == static_cast<int>(i) ? 1 : 0);
    if (!c.options.empty()) {
      line += L" first \"" + c.options.front() + L"\" last \"" + c.options.back() + L"\"";
      if (c.kind == Kind::PagerCard) {
        line += c.value >= 0.0 && static_cast<size_t>(std::lround(c.value)) < c.options.size()
                    ? L" chosen \"" + c.options[static_cast<size_t>(std::lround(c.value))] + L"\""
                    : L" chosen OUT-OF-RANGE";
      }
    }
    if (c.kind == Kind::PagerCard) line += L" cells " + std::to_wstring(c.optionRects.size());
    if (c.kind == Kind::AppList) {
      line += L", rowH " + std::to_wstring(c.rowHeight);
      for (size_t k = 0; k < c.options.size(); ++k) {
        line += L" | " + c.options[k] + L" -> page " +
                std::to_wstring(k < c.pages.size() ? c.pages[k] : -1);
      }
    }
    logger_(line);
  }
  return L"page " + std::to_wstring(page_) + L": " + std::to_wstring(controls_.size()) + L" controls.";
}

std::wstring SettingsWindow::DebugScrollTo(int pixels) {
  if (hwnd_ == nullptr) return L"no window";
  // Set the offset first: Layout() places every row against scroll_, so laying out before the
  // change left the window showing the old positions (the style grid looked unscrollable).
  scroll_ = std::min(std::max(0, pixels), std::max(0, contentHeight_));
  Layout();
  scroll_ = std::min(scroll_, maxScroll_);
  Layout();
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  return L"scroll " + std::to_wstring(scroll_) + L" of max " + std::to_wstring(maxScroll_) + L".";
}

std::wstring SettingsWindow::DebugHoverPagerCard(int card) {
  if (hwnd_ == nullptr) return L"no window";
  std::vector<int> cards;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::PagerCard) cards.push_back(static_cast<int>(i));
  }
  if (cards.empty()) return L"no cards";
  if (card < 0 || static_cast<size_t>(card) >= cards.size()) card = 0;
  const Control& grid = controls_[static_cast<size_t>(cards[static_cast<size_t>(card)])];
  const RECT rect = grid.rect;
  RECT cell = rect;
  if (static_cast<size_t>(card) < grid.optionRects.size()) cell = grid.optionRects[static_cast<size_t>(card)];
  const LPARAM at = MAKELPARAM((cell.left + cell.right) / 2, (cell.top + cell.bottom) / 2);
  debugPointerAt_.x = (cell.left + cell.right) / 2;
  debugPointerAt_.y = (cell.top + cell.bottom) / 2;
  debugPointer_ = true;
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, at);
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  return L"cards " + std::to_wstring(cards.size()) + L", hover card " + std::to_wstring(card) +
         L" at " + std::to_wstring((rect.left + rect.right) / 2) + L"," +
         std::to_wstring((rect.top + rect.bottom) / 2) + L" rect " + std::to_wstring(rect.left) +
         L"," + std::to_wstring(rect.top) + L" " + std::to_wstring(rect.right) + L"," +
         std::to_wstring(rect.bottom) + L", cell " + std::to_wstring(cell.left) + L"," +
         std::to_wstring(cell.top) + L" " + std::to_wstring(cell.right) + L"," +
         std::to_wstring(cell.bottom) + L", pagerCell " + std::to_wstring(pagerCell_) + L".";
}

std::wstring SettingsWindow::DebugSnapshot(const std::wstring& path) {
  if (hwnd_ == nullptr) return L"no window";
  RECT client{};
  GetClientRect(hwnd_, &client);
  const int width = static_cast<int>(client.right);
  const int height = static_cast<int>(client.bottom);
  if (width <= 0 || height <= 0) return L"no client";

  HDC screen = GetDC(nullptr);
  HDC memory = CreateCompatibleDC(screen);
  HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
  HGDIOBJ previous = SelectObject(memory, bitmap);
  PaintInto(memory);
  SelectObject(memory, previous);
  DeleteDC(memory);
  ReleaseDC(nullptr, screen);

  std::wstring result = L"snapshot " + std::to_wstring(width) + L"x" + std::to_wstring(height);
  IWICImagingFactory* factory = nullptr;
  IWICBitmap* source = nullptr;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  IPropertyBag2* options = nullptr;
  const HRESULT init = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&factory));
  HRESULT step = init;
  if (SUCCEEDED(step)) step = factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, &source);
  if (SUCCEEDED(step)) step = factory->CreateStream(&stream);
  if (SUCCEEDED(step)) step = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (SUCCEEDED(step)) step = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (SUCCEEDED(step)) step = encoder->Initialize(stream, WICBitmapEncoderNoCache);
  if (SUCCEEDED(step)) step = encoder->CreateNewFrame(&frame, &options);
  if (SUCCEEDED(step)) step = frame->Initialize(options);
  if (SUCCEEDED(step)) step = frame->WriteSource(source, nullptr);
  if (SUCCEEDED(step)) step = frame->Commit();
  if (SUCCEEDED(step)) step = encoder->Commit();
  if (options != nullptr) options->Release();
  if (frame != nullptr) frame->Release();
  if (encoder != nullptr) encoder->Release();
  if (stream != nullptr) stream->Release();
  if (source != nullptr) source->Release();
  if (factory != nullptr) factory->Release();
  DeleteObject(bitmap);
  result += SUCCEEDED(step) ? L" saved" : L" failed";
  return result;
}
int SettingsWindow::HitTest(POINT pt) const {
  for (size_t i = 0; i < controls_.size(); ++i) {
    const Control& control = controls_[i];
    if (control.kind == Kind::Info || control.kind == Kind::Section) continue;
    const RECT& rect = control.kind == Kind::Toggle || control.kind == Kind::Button
                           ? control.card
                           : control.rect;
    if (PtInRect(&rect, pt)) return static_cast<int>(i);
    // The + button of a font row sits beside the dropdown, outside its rect.
    if (control.hasAddButton && PtInRect(&control.addRect, pt)) return static_cast<int>(i);
  }
  return -1;
}

std::wstring SettingsWindow::DebugClearCacheLabel() const {
  for (const Control& control : controls_) {
    if (control.kind == Kind::Button &&
        (control.label == L"Clear icon cache" || control.label == L"Icon cache cleared")) {
      return control.label;
    }
  }
  return L"?";
}

std::wstring SettingsWindow::DebugClickButton(const wchar_t* wanted) {
  int index = -1;
  for (size_t i = 0; i < controls_.size(); ++i) {
    if (controls_[i].kind == Kind::Button && controls_[i].label == wanted) {
      index = static_cast<int>(i);
      break;
    }
  }
  if (index < 0 || hwnd_ == nullptr) return std::wstring(L"no button '") + wanted + L"'";
  const RECT card = controls_[static_cast<size_t>(index)].card;
  const LPARAM at = MAKELPARAM((card.left + card.right) / 2, (card.top + card.bottom) / 2);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, at);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, at);
  // The button's own work runs inside the release; the rebuild that follows is posted.
  MSG message{};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  const std::wstring label = DebugClearCacheLabel();
  return std::wstring(L"clicked '") + wanted + L"' at " +
         std::to_wstring((card.left + card.right) / 2) + L"," +
         std::to_wstring((card.top + card.bottom) / 2) + L", row now says '" + label + L"'";
}

std::wstring SettingsWindow::DebugAddToScreen(int option) {
  auto findRow = [this]() {
    for (size_t i = 0; i < controls_.size(); ++i) {
      if (controls_[i].kind == Kind::Picker && controls_[i].label == L"Add to screen") {
        return static_cast<int>(i);
      }
    }
    return -1;
  };
  const int index = findRow();
  if (index < 0 || hwnd_ == nullptr) return L"no row";
  const RECT row = controls_[static_cast<size_t>(index)].rect;
  const LPARAM press = MAKELPARAM((row.left + row.right) / 2, (row.top + row.bottom) / 2);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, press);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, press);
  // The rows only exist after a frame has painted them.
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  std::wstring out = L"row " + std::to_wstring(index) + L", open " + std::to_wstring(openPicker_) +
                     L", rows " + std::to_wstring(pickerItems_.size()) + L", box " +
                     std::to_wstring(pickerBox_.left) + L"," + std::to_wstring(pickerBox_.top) +
                     L" " + std::to_wstring(pickerBox_.right) + L"," +
                     std::to_wstring(pickerBox_.bottom);
  if (option < 0 || static_cast<size_t>(option) >= pickerItems_.size()) return out + L", not picked";
  const RECT item = pickerItems_[static_cast<size_t>(option)];
  const LPARAM choose = MAKELPARAM((item.left + item.right) / 2, (item.top + item.bottom) / 2);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, choose);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, choose);
  // Choosing posts the deferred commit; run the queue so the value is applied here.
  MSG message{};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  const int again = findRow();
  const std::wstring shown =
      again >= 0 && static_cast<size_t>(again) < controls_.size()
          ? controls_[static_cast<size_t>(again)].options[static_cast<size_t>(
                std::lround(controls_[static_cast<size_t>(again)].value))]
          : L"?";
  return out + L", picked option " + std::to_wstring(option) + L" -> " + shown;
}

void SettingsWindow::HandleControlActivate(int index, bool increment) {
  if (index < 0 || index >= static_cast<int>(controls_.size())) return;
  const Control& control = controls_[index];
  switch (control.kind) {
    case Kind::Toggle:
      if (control.onSet) control.onSet(control.value > 0.5 ? 0.0 : 1.0);
      Commit();
      BuildPage(page_);
      Layout();
      Repaint();
      break;
    case Kind::Stepper: {
      const double next = std::min(
          control.maxValue,
          std::max(control.minValue, control.value + (increment ? control.step : -control.step)));
      if (next != control.value) {
        if (control.onSet) control.onSet(next);
        Commit();
        BuildPage(page_);
        Layout();
        Repaint();
      }
      break;
    }
    case Kind::Cycle: {
      const int count = static_cast<int>(control.options.size());
      if (count <= 0) break;
      const double next = std::fmod(control.value + 1.0, static_cast<double>(count));
      if (control.onSet) control.onSet(next);
      Commit();
      BuildPage(page_);
      Layout();
      Repaint();
      break;
    }
    case Kind::Button:
      if (control.onPress) control.onPress();
      break;
    default:
      break;
  }
}

void SettingsWindow::HandleSliderDrag(int index, POINT pt) {
  if (index < 0 || index >= static_cast<int>(controls_.size())) return;
  Control& control = controls_[index];
  if (control.kind != Kind::Slider) return;
  // Same geometry the rail is drawn with: 8 px in from the left, and on the right the 56 px value
  // badge plus a knob radius and its gap, so the knob lands under the pointer at either end.
  const int trackLeft = control.rect.left + Scale(8, dpi_);
  const int trackRight = control.rect.right - Scale(72, dpi_);
  const int clamped = std::min(std::max(static_cast<int>(pt.x), trackLeft), trackRight);
  const double fraction =
      trackRight == trackLeft ? 0.0
                              : static_cast<double>(clamped - trackLeft) / (trackRight - trackLeft);
  double value = control.minValue + fraction * (control.maxValue - control.minValue);
  if (control.step > 0.0) {
    // Snap to the old stepper's increments, so a dragged value is still one of the expected ones.
    value = control.minValue + std::round((value - control.minValue) / control.step) * control.step;
    value = std::min(control.maxValue, std::max(control.minValue, value));
  }
  control.value = value;
  if (control.onSet) control.onSet(value);
  Settings preview = draft_;
  SettingsSanitize(preview);
  if (callbacks_.onSettingsPreview) callbacks_.onSettingsPreview(preview);
  Repaint();
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    auto* self = static_cast<SettingsWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_ = hwnd;
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }
  auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self == nullptr) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_PAINT:
      Paint();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) {
        dpi_ = DpiForWindowSafe(hwnd_);
        canvas_.Reset();
        Layout();
        Repaint();
      }
      return 0;
    case WM_LBUTTONDOWN: {
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      SetFocus(hwnd_);
      if (HandlePickerMouse(WM_LBUTTONDOWN, lParam)) return 0;
      if (HandleListMouse(WM_LBUTTONDOWN, lParam)) return 0;
      if (HandleChipMouse(WM_LBUTTONDOWN, lParam)) return 0;
      for (int i = 0; i < 9; ++i) {
        if (PtInRect(&navRects_[i], pt)) {
          SetPage(i);
          return 0;
        }
      }
      const int index = HitTest(pt);
      if (index >= 0 && controls_[index].hasAddButton && PtInRect(&controls_[index].addRect, pt)) {
        // The + button: pick a font file with Explorer, then rebuild so the new card shows up.
        std::wstring family;
        if (callbacks_.onPickCustomFont) family = callbacks_.onPickCustomFont();
        if (!family.empty()) {
          BuildPage(page_);
          Layout();
          Repaint();
        }
        return 0;
      }
      if (index >= 0 && controls_[index].kind == Kind::PagerCard) {
        // One click on a card picks that design, saves it and rebuilds the page so the tick moves.
        for (size_t i = 0; i < controls_[index].optionRects.size(); ++i) {
          if (!PtInRect(&controls_[index].optionRects[i], pt)) continue;
          draft_.pagerStyle = PagerStyleAt(static_cast<int>(i)).id;
          Commit();
          BuildPage(page_);
          Layout();
          Repaint();
          return 0;
        }
        return 0;
      }
      if (index >= 0 && controls_[index].kind == Kind::FontList) {
        for (size_t i = 0; i < controls_[index].optionRects.size(); ++i) {
          if (PtInRect(&controls_[index].optionRects[i], pt)) {
            if (i < controls_[index].minusRects.size() &&
                PtInRect(&controls_[index].minusRects[i], pt)) {
              if (callbacks_.onRemoveFont && i < controls_[index].options.size()) {
                callbacks_.onRemoveFont(controls_[index].options[i]);
              }
              BuildPage(page_);
              Layout();
              Repaint();
              return 0;
            }
            const std::function<void(double)> setter = controls_[index].onSet;
            if (setter) setter(static_cast<double>(i));
            // Deferred rebuild: applying a card rewrites the settings, and the dropdown above has to
            // show the same family. Doing it after the click keeps the handler safe.
            PostMessage(hwnd_, kRebuildLater, 0, 0);
            return 0;
          }
        }
        return 0;
      }
      if (index >= 0 && controls_[index].kind == Kind::Palette) {
        // Inline palette: the spectrum first, then the chips; nothing is rebuilt before the click is
        // fully resolved.
        if (PtInRect(&paletteStrip_, pt)) {
          const float height = static_cast<float>(paletteStrip_.bottom - paletteStrip_.top);
          const float hue =
              height > 0.0f ? (static_cast<float>(pt.y) - paletteStrip_.top) / height : 0.0f;
          const std::function<void(unsigned)> pick = controls_[index].onColorPicked;
          if (pick) pick(ColorFromHsv(std::clamp(hue, 0.0f, 0.999f), 0.78f, 0.82f));
          PostMessage(hwnd_, kCommitLater, 0, 0);
          return 0;
        }
        int cellIndex = -1;
        for (size_t i = 0; i < controls_[index].optionRects.size(); ++i) {
          if (PtInRect(&controls_[index].optionRects[i], pt)) cellIndex = static_cast<int>(i);
        }
        if (cellIndex >= 0) {
          controls_[index].value = static_cast<double>(cellIndex);
          const std::function<void(double)> setter = controls_[index].onSet;
          if (setter) setter(static_cast<double>(cellIndex));
          PostMessage(hwnd_, kCommitLater, 0, 0);
        }
        return 0;
      }
      if (index >= 0 && controls_[index].kind == Kind::Segment) {
        // Take everything needed out of the control before calling its setter: a setter may rebuild
        // this page, which would free the control we are standing on.
        int chosen = -1;
        for (const RECT& pill : controls_[index].optionRects) {
          if (PtInRect(&pill, pt)) chosen = static_cast<int>(&pill - controls_[index].optionRects.data());
        }
        if (chosen < 0) return 0;
        if (chosen != static_cast<int>(std::lround(controls_[index].value))) {
          const int previous = static_cast<int>(std::lround(controls_[index].value));
          const std::vector<RECT>& rects = controls_[index].optionRects;
          if (previous >= 0 && previous < static_cast<int>(rects.size()) &&
              static_cast<size_t>(chosen) < rects.size()) {
            segAnimFrom_ = rects[static_cast<size_t>(previous)];
            segAnimIndex_ = index;
            segAnimStart_ = GetTickCount();
            SetTimer(hwnd_, kSegTimerId, 15, nullptr);
          }
          controls_[index].value = static_cast<double>(chosen);
          const std::function<void(double)> setter = controls_[index].onSet;
          if (setter) setter(static_cast<double>(chosen));
          PostMessage(hwnd_, kCommitLater, 0, 0);
        }
        Repaint();
        return 0;
      }
      if (index >= 0) {
        pressedIndex_ = index;
        if (controls_[index].kind == Kind::Slider) {
          dragIndex_ = index;
          SetCapture(hwnd_);
          HandleSliderDrag(index, pt);
        }
      }
      return 0;
    }
    case WM_SETCURSOR: {
      // A hand over anything clickable: the palette chips in particular are small targets, and the
      // pointer has to say so.
      POINT cursor{};
      GetCursorPos(&cursor);
      ScreenToClient(hwnd_, &cursor);
      const int index = HitTest(cursor);
      if (index >= 0) {
        const Kind kind = controls_[static_cast<size_t>(index)].kind;
        if (kind == Kind::Palette || kind == Kind::Picker || kind == Kind::Segment ||
            kind == Kind::Button) {
          SetCursor(LoadCursorW(nullptr, IDC_HAND));
          return TRUE;
        }
      }
      break;
    }
    case WM_MOUSEMOVE: {
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (openPicker_ >= 0 && HandlePickerMouse(WM_MOUSEMOVE, lParam)) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&track);
        return 0;
      }
      {
        // Inline palettes: remember which chip is under the pointer and show a hand cursor, so the
        // swatch reads as clickable and the plus mark appears on it.
        const int index = HitTest(pt);
        int hoveredChip = -1;
        if (index >= 0 && controls_[index].kind == Kind::Palette) {
          for (size_t i = 0; i < controls_[index].optionRects.size(); ++i) {
            if (PtInRect(&controls_[index].optionRects[i], pt)) {
              hoveredChip = static_cast<int>(i);
            }
          }
        }
        if (hoveredChip != paletteHover_) {
          paletteHover_ = hoveredChip;
          Repaint();
        }
        if (hoveredChip >= 0 || (index >= 0 && controls_[index].kind == Kind::Palette)) {
          SetCursor(LoadCursorW(nullptr, IDC_HAND));
        }
      }
      if (HandleListMouse(WM_MOUSEMOVE, lParam)) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&track);
        return 0;
      }
      if (chipDrag_ >= 0 && HandleChipMouse(WM_MOUSEMOVE, lParam)) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&track);
        return 0;
      }
      if (chipDrag_ < 0) {
        HandleChipMouse(WM_MOUSEMOVE, lParam);   // hover highlight only
      }
      if (dragIndex_ >= 0) {
        HandleSliderDrag(dragIndex_, pt);
        return 0;
      }
      const int index = HitTest(pt);
      int cardCell = -1;
      if (index >= 0 && controls_[index].kind == Kind::PagerCard) {
        for (size_t i = 0; i < controls_[index].optionRects.size(); ++i) {
          if (PtInRect(&controls_[index].optionRects[i], pt)) cardCell = static_cast<int>(i);
        }
      }
      if (cardCell != pagerCell_) {
        pagerCell_ = cardCell;
        if (logger_ != nullptr) {
          logger_(L"Style grid: pointer on card " + std::to_wstring(cardCell) + L" of " +
                  std::to_wstring(index >= 0 ? static_cast<int>(controls_[index].optionRects.size())
                                            : 0) +
                  L".");   // -1 means the pointer left the grid
        }
        Repaint();
      }
      if (index != hoverIndex_) {
        hoverIndex_ = index;
        Repaint();
      }
      TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
      TrackMouseEvent(&track);
      return 0;
    }
    case WM_CAPTURECHANGED:
      // Another window took the mouse in the middle of a drag: drop the gesture, or the next plain
      // click reuses the stale row and reorders or deletes something the user never touched.
      if (reinterpret_cast<HWND>(lParam) != hwnd_) CancelDrags();
      return 0;
    case WM_MOUSELEAVE:
      if (hoverIndex_ != -1 || hoverListRow_ != -1 || hoverScreenRow_ != -1 ||
          chipHover_ != -1 || pagerCell_ != -1) {
        hoverIndex_ = -1;
        hoverListRow_ = -1;
        hoverScreenRow_ = -1;
        hoverScreenMinus_ = false;
        hoverScreenPlus_ = false;
        chipHover_ = -1;
        pagerCell_ = -1;
        Repaint();
      }
      return 0;
    case WM_LBUTTONUP: {
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (openPicker_ >= 0 && HandlePickerMouse(WM_LBUTTONUP, lParam)) return 0;
      if (HandleListMouse(WM_LBUTTONUP, lParam)) return 0;
      if (chipDrag_ >= 0 && HandleChipMouse(WM_LBUTTONUP, lParam)) return 0;
      if (dragIndex_ >= 0) {
        dragIndex_ = -1;
        ReleaseCapture();
        Commit();
        return 0;
      }
      const int index = HitTest(pt);
      if (index >= 0 && index == pressedIndex_) {
        bool increment = true;
        if (controls_[index].kind == Kind::Stepper) {
          const int width = controls_[index].rect.right - controls_[index].rect.left;
          increment = (pt.x - controls_[index].rect.left) > width / 3;
        }
        HandleControlActivate(index, increment);
      }
      pressedIndex_ = -1;
      return 0;
    }
    case kCommitLater:
      if (pendingPicker_ >= 0) {
        const int control = pendingPicker_;
        const double value = pendingPickerValue_;
        pendingPicker_ = -1;
        SelectPickerOption(control, value);   // setter + one Commit + one Layout + one Repaint
      } else {
        Commit();
        Repaint();
      }
      return 0;
    case kRebuildLater:
      // After a click that changed the settings: the font dropdown and the cards under it must
      // agree on which family is selected, and only a rebuild makes them.
      BuildPage(page_);
      Layout();
      Repaint();
      return 0;
    case WM_MOUSEWHEEL: {
      // While a flyout is open the wheel belongs to it, not to the page behind it.
      if (openPicker_ >= 0 && static_cast<size_t>(openPicker_) < controls_.size()) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        pickerScroll_ = std::max(0, pickerScroll_ - (delta / WHEEL_DELTA) * 3);
        Repaint();
        return 0;
      }
      if (maxScroll_ > 0) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const int step = Scale(56, dpi_);
        scroll_ = std::min(maxScroll_, std::max(0, scroll_ - (delta / WHEEL_DELTA) * step));
        Layout();
        Repaint();
      }
      return 0;
    }
    case WM_KEYDOWN:
      if (wParam == VK_ESCAPE) {
        Hide();
        return 0;
      }
      return 0;
    case WM_TIMER:
      if (wParam == kChipTimerId) {
        // Chip slide: repaint every tick, ease the step-aside, stop when nothing is moving.
        bool stepping = false;
        for (int i = 0; i < 4; ++i) {
          const float diff = chipShiftGoal_[i] - chipShift_[i];
          if (std::fabs(diff) > 0.001f) {
            chipShift_[i] += diff * 0.35f;   // exponential ease, settles in a few frames
            if (std::fabs(chipShiftGoal_[i] - chipShift_[i]) < 0.01f) chipShift_[i] = chipShiftGoal_[i];
            stepping = true;
          }
        }
        bool screenStepping = false;
        for (size_t i = 0; i < screenShift_.size(); ++i) {
          const float goal = i < screenShiftGoal_.size() ? screenShiftGoal_[i] : 0.0f;
          const float diff = goal - screenShift_[i];
          if (std::fabs(diff) > 0.001f) {
            screenShift_[i] += diff * 0.35f;   // same exponential ease as the chips
            if (std::fabs(goal - screenShift_[i]) < 0.01f) screenShift_[i] = goal;
            screenStepping = true;
          }
        }
        bool appStepping = false;
        for (size_t i = 0; i < appShift_.size(); ++i) {
          const float goal = i < appShiftGoal_.size() ? appShiftGoal_[i] : 0.0f;
          const float diff = goal - appShift_[i];
          if (std::fabs(diff) > 0.001f) {
            appShift_[i] += diff * 0.35f;
            if (std::fabs(goal - appShift_[i]) < 0.01f) appShift_[i] = goal;
            appStepping = true;
          }
        }
        if (GetTickCount() - chipAnimStart_ >= static_cast<DWORD>(std::max(60, chipAnimMs_))) {
          chipAnimating_ = false;
        }
        if (!chipAnimating_ && !stepping && !screenStepping && !appStepping && chipDrag_ < 0 &&
            !screenDragPending_ && !dragRowPending_) {
          KillTimer(hwnd_, kChipTimerId);
        }
        Repaint();
        return 0;
      }
      if (wParam == kSegTimerId) {
        if (segAnimIndex_ >= 0 && GetTickCount() - segAnimStart_ >= 170) {
          segAnimIndex_ = -1;
          KillTimer(hwnd_, kSegTimerId);
        }
        Repaint();
        return 0;
      }
      if (wParam == kClearCacheTimerId) {
        clearCacheFlash_ = false;
        KillTimer(hwnd_, kClearCacheTimerId);
        BuildPage(page_);
        Layout();
        Repaint();
        return 0;
      }
      if (wParam == statsTimer_ && page_ == 6) {
        BuildPage(6);
        Layout();
        Repaint();
        return 0;
      }
      break;
    case WM_ACTIVATE:
      // Losing the foreground ends the preview: the shutter is a preview of this window, not a
      // popup that outlives it. Coming back re-opens it.
      if (LOWORD(wParam) == WA_INACTIVE) {
        if (callbacks_.onClosed) callbacks_.onClosed();
      } else if (LOWORD(wParam) == WA_ACTIVE || LOWORD(wParam) == WA_CLICKACTIVE) {
        if (callbacks_.onActivated) callbacks_.onActivated();
      }
      break;
    case WM_DROPFILES: {
      // Files dropped on the settings window are added to the shutter: the same gesture as dropping
      // them on the panel, in the place where the list is managed.
      auto drop = reinterpret_cast<HDROP>(wParam);
      std::vector<std::wstring> paths;
      const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
      for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        if (length == 0) continue;
        std::wstring path(length + 1, L'\0');
        const UINT copied = DragQueryFileW(drop, i, path.data(), length + 1);
        if (copied > 0) {
          path.resize(copied);
          paths.push_back(std::move(path));
        }
      }
      DragFinish(drop);
      if (!paths.empty() && callbacks_.onDroppedFiles) {
        // A drop is "the next file or folder", so it goes where the Add to screen row points - the
        // buttons next to it already honour that choice, and the drop used to ignore it.
        const int screens = std::max(1, callbacks_.onScreenCount ? callbacks_.onScreenCount() : 1);
        callbacks_.onDroppedFiles(std::move(paths), std::clamp(addToPage_, 0, screens - 1));
      }
      BuildPage(page_);
      Layout();
      Repaint();
      return 0;
    }
    case WM_CLOSE:
      Hide();
      return 0;
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wParam);
      const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
      SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                   suggested->right - suggested->left, suggested->bottom - suggested->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      canvas_.Reset();
      BuildPage(page_);
      Layout();
      Repaint();
      return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
      ApplyThemeToWindow();
      Repaint();
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}

}  // namespace tt
