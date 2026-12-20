// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "ui/LauncherWindow.h"

#include "common/PanelGeometry.h"
#include "common/Util.h"
#include "platform/Theme.h"
#include "ui/Glyphs.h"
#include "ui/Pager.h"

#include <d2d1helper.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace tt {

// The gutter the scroll bar and its halo are allowed to use. Rows stop before it, so no width or
// glow setting can ever push the bar into a row or its hover halo.
int ScrollGutter(const Settings& settings, float scale, int dpi, bool hasScroll) {
  int gutter = MulDiv(6, dpi, 96);
  if (!hasScroll) return gutter;
  const float barWidth = static_cast<float>(std::clamp(settings.scrollbarWidth, 2, 8)) * scale;
  const float glow = static_cast<float>(std::clamp(settings.scrollbarGlow, 0, 100)) / 100.0f;
  const float haloHalf = barWidth * (0.5f + 1.25f * glow);   // how far the halo reaches inside
  // The clear channel stays small and only breathes a little with the glow: whatever the halo
  // reaches is already accounted for by `haloHalf`, so this is the visible air between the row
  // highlight and the *outer edge* of the halo (or the bar itself when there is no halo).
  const float gap = (5.0f + 3.0f * glow) * scale;
  return std::max(gutter, static_cast<int>(std::ceil(0.5f * scale + barWidth / 2.0f + haloHalf + gap)));
}

// How long the scroll thumb stays flexed after it hits an end, in ms.
constexpr float kThumbBendMs = 320.0f;
constexpr int kThumbBendTimerId = 0x7E51;
constexpr int kPageSlideTimerId = 0x7E52;
constexpr UINT_PTR kRefreshSpinTimerId = 0x7E53;
// One turn of the refresh glyph: long enough to read as "re-read the icons", short enough to stay
// out of the way of the click.
constexpr ULONGLONG kRefreshSpinMs = 650;

// The pager strip that floats above the panel (logical px at 96 DPI, plus its gap to the panel).
constexpr int kPagerStripLogical = 40;
constexpr int kPagerGapLogical = 8;

namespace {
int PagerExtraPx(const Settings& settings, UINT dpi) {
  (void)settings;
  return MulDiv(kPagerStripLogical + kPagerGapLogical, static_cast<int>(dpi), 96);
}
}  // namespace

// The four commands in the strip above the list, with the Segoe glyph that goes with each.
struct ActionEntry {
  const wchar_t* glyph;
  const wchar_t* label;
};
const ActionEntry kActions[] = {{L"\uE710", L"Add"},
                                {L"\uE72C", L"Refresh"},
                                {L"\uE713", L"Settings"},
                                {L"\uE7E8", L"Exit"}};
constexpr int kActionCount = 4;
constexpr int kActionCellLogical = 46;   // height of one button in the 2x2 card
// The card is read like a page: top-left Add, top-right Refresh, bottom-left Exit, bottom-right
// Settings. Each cell names the command it runs.
// The two rows of the block, in their default order: {Add, Refresh} above, {Exit, Settings} below.
// Left to right: Add, Refresh, Exit, Settings (indices into kActions).
constexpr int kActionCellCommand[4] = {0, 1, 3, 2};
// The add sheet that the "+" cell drops open: one more bead (the pagination dot), a folder, and an
// application, shortcut or file. Plain Segoe glyphs like the four commands; no labels.
constexpr int kAddSheetRows = 3;
const wchar_t* const kAddSheetGlyphs[kAddSheetRows] = {L"\uF127", L"\uE8B7", L"\uE7C3"};
namespace {

constexpr wchar_t kLauncherClass[] = L"TaskTile.Launcher";

// A layered tool window does not take the foreground reliably: when the process was started by
// another one (the pinned shortcut, a second instance forwarding --show) Windows keeps the
// foreground lock on the caller and SetForegroundWindow() silently fails. Without the foreground
// the window never receives WM_ACTIVATE/WA_INACTIVE, so an outside click could not close it.
// Attaching to the foreground thread's input queue lifts the lock for the duration of the call.
void ForceForeground(HWND hwnd) {
  const HWND foreground = GetForegroundWindow();
  const DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
  const DWORD ownThread = GetCurrentThreadId();
  bool attached = false;
  if (foregroundThread != 0 && foregroundThread != ownThread) {
    attached = AttachThreadInput(foregroundThread, ownThread, TRUE) != FALSE;
  }
  BringWindowToTop(hwnd);
  SetForegroundWindow(hwnd);
  SetActiveWindow(hwnd);
  SetFocus(hwnd);
  if (attached) AttachThreadInput(foregroundThread, ownThread, FALSE);
}

constexpr UINT_PTR kAnimationTimerId = 2;
constexpr UINT kForegroundWatchMessage = WM_APP + 21;
// Posted by the low-level input hooks when input lands outside the panel.
constexpr UINT kOutsideInputMessage = WM_APP + 22;
constexpr UINT kRepaintMessage = WM_APP + 31;
// Posted after the item list changes so the panel can be re-measured once the drop's own call
// stack has unwound; resizing the window from inside OLE's Drop would disturb the drag.
constexpr UINT kRelayoutMessage = WM_APP + 23;

// Fallback for the cases where the foreground lock cannot be lifted at all (another process holds
// the foreground and refuses to attach): any switch of the foreground window to another process
// closes the panel. Out-of-context system event hooks are delivered to this thread's queue, so the
// callback never runs arbitrary code inside another process.
LauncherWindow* g_watchOwner = nullptr;

// True from the moment a button goes down anywhere until it comes up again. While a gesture is in
// flight we must not close the panel: dragging a file from Explorer onto the panel starts with a
// press outside it, and the drag source taking the foreground must not be mistaken for the user
// clicking away.
bool g_gestureActive = false;

// Installed only while the panel is open. Activating the panel is not something Windows guarantees
// for a layered popup (the foreground lock may be held by the process that launched us), and
// without activation neither WM_ACTIVATE/WA_INACTIVE nor EVENT_SYSTEM_FOREGROUND is delivered when
// the user clicks another window - the panel then stays open forever. The input hooks observe the
// click itself, which works regardless of who owns the foreground.
LauncherWindow* g_inputOwner = nullptr;
bool g_pressedOutside = false;

bool HasClass(HWND window, const wchar_t* const* names, size_t count) {
  if (window == nullptr) return false;
  wchar_t name[64]{};
  if (GetClassNameW(window, name, ARRAYSIZE(name)) == 0) return false;
  for (size_t i = 0; i < count; ++i) {
    if (wcscmp(name, names[i]) == 0) return true;
  }
  return false;
}

// Windows 11 draws the taskbar buttons with XAML, so a click on one of them lands on a child of
// Shell_TrayWnd rather than on the button itself.
bool IsShellChromeForeground(HWND window) {
  static const wchar_t* const kChromeClasses[] = {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                                  L"Progman",       L"WorkerW"};
  return HasClass(window, kChromeClasses, ARRAYSIZE(kChromeClasses));
}

void CALLBACK ForegroundCallback(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG child,
                                 DWORD, DWORD) {
  if (event != EVENT_SYSTEM_FOREGROUND || object != OBJID_WINDOW || child != CHILDID_SELF) return;
  if (g_watchOwner == nullptr) return;
  // A click on the taskbar or on the desktop is handled by the input hooks; the transient
  // foreground change it produces must not count as "the user went somewhere else".
  if (IsShellChromeForeground(hwnd)) return;
  // A foreground change to one of our own windows (the taskbar host, the settings window, an owned
  // popup) is not the user leaving: the host window toggles the panel itself, and closing here
  // would make that same click reopen the panel one moment later.
  DWORD foregroundPid = 0;
  if (hwnd != nullptr) GetWindowThreadProcessId(hwnd, &foregroundPid);
  if (foregroundPid == GetCurrentProcessId()) return;
  PostMessageW(g_watchOwner->Hwnd(), kForegroundWatchMessage, 0, 0);
}

bool IsPressMessage(WPARAM message) {
  return message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN ||
         message == WM_XBUTTONDOWN;
}

bool IsReleaseMessage(WPARAM message) {
  return message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP ||
         message == WM_XBUTTONUP;
}

static bool g_pressedOnOwnButton = false;

LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && g_inputOwner != nullptr) {
    const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
    const POINT pt = info->pt;
    if (IsPressMessage(wParam)) {
      g_gestureActive = true;
      // Remember where the gesture started: a press inside the panel followed by a drag to the
      // outside (or a drag-and-drop of a file onto the panel) must not count as an outside click.
      g_pressedOutside = !g_inputOwner->IsScreenPointOverWindow(pt) &&
                         !g_inputOwner->IsScreenPointOverOwnProcess(pt);
      // A gesture that starts on our own taskbar icon is the user asking for the menu (right-click)
      // or for the shutter itself (left-click) - never an "outside" click.
      g_pressedOnOwnButton = g_inputOwner->isOwnButtonPoint && g_inputOwner->isOwnButtonPoint(pt);
    } else if (IsReleaseMessage(wParam)) {
      const bool outside = !g_inputOwner->IsScreenPointOverWindow(pt);
      // Any click that started and ended outside the panel puts the shutter away - including the
      // taskbar itself, where an empty stretch is the natural place to click when you are done.
      // A click on our own icon closes here too; the toggle that follows is debounced, so it can
      // never turn this into a reopen. Exception: a click that went down on our own icon and merely
      // released there - that gesture *opened* the panel, and closing it on the release made the
      // first click appear to do nothing.
      if (g_pressedOutside && outside && !g_inputOwner->IsGestureOnOwnButton() &&
          !g_pressedOnOwnButton) {
        g_inputOwner->RequestOutsideClose();
      }
      g_pressedOutside = false;
      g_pressedOnOwnButton = false;
      g_gestureActive = false;
    }
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK KeyboardHookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && g_inputOwner != nullptr && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
    const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (info->vkCode == VK_ESCAPE) g_inputOwner->RequestEscapeClose();
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

// Most of the travel happens in the first fifth of the time: the panel is there before the eye has
// finished moving to it, which is what makes it feel instant rather than animated. Expo rather
// than quint, because a shutter that eases in reads as slow however short it is.
float EaseOutExpo(float t) {
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  if (t >= 1.0f) return 1.0f;
  return 1.0f - std::pow(2.0f, -10.0f * t);
}
float EaseOutCubic(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  const float u = 1.0f - t;
  return 1.0f - u * u * u;
}
float EaseOutQuad(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  const float u = 1.0f - t;
  return 1.0f - u * u;
}
float EaseOutSine(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return std::sin(t * 1.5707963f);
}
float EaseOutBack(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  const float c1 = 1.20158f;
  const float c3 = c1 + 1.0f;
  const float u = t - 1.0f;
  return 1.0f + c3 * u * u * u + c1 * u * u;
}
float EaseOutElastic(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  if (t <= 0.0f) return 0.0f;
  if (t >= 1.0f) return 1.0f;
  const float c4 = 6.2831853f / 3.0f;
  return std::pow(2.0f, -10.0f * t) * std::sin((t * 10.0f - 0.75f) * c4) + 1.0f;
}
// Each style gets the curve that makes it read as itself: the curtain keeps the fast expo settle,
// a slide glides out cubically, pop snaps with a small overshoot, spring really springs, bloom
// opens softly, glide is a gentle sine and fade is plain linear. Before this every style shared one
// curve and the opening jumped a third of the way in, so all seven looked the same.
float StyleEase(const std::wstring& style, float raw) {
  if (style == L"Slide") return EaseOutCubic(raw);
  if (style == L"Pop") return EaseOutBack(raw);
  if (style == L"Spring") return EaseOutElastic(raw);
  if (style == L"Bloom") return EaseOutQuad(raw);
  if (style == L"Glide") return EaseOutSine(raw);
  if (style == L"Fade") return std::clamp(raw, 0.0f, 1.0f);
  return EaseOutExpo(raw);   // Curtain
}

}  // namespace

LauncherWindow::~LauncherWindow() { Destroy(); }

bool LauncherWindow::Create(HINSTANCE instance, Callbacks callbacks) {
  instance_ = instance;
  callbacks_ = std::move(callbacks);

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kLauncherClass;
  if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kLauncherClass,
                          L"TaskTile launcher", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, instance,
                          this);
  if (hwnd_ == nullptr) return false;

  dropTarget_ = DropTarget::Create(
      hwnd_,
      [this](std::vector<std::wstring> paths) { AcceptDroppedPaths(std::move(paths)); },
      [this](bool hovering) {
        dragging_ = hovering;
        Repaint();
      });

  // The OLE drop target gives the "drop to add" cursor, but the shell can also deliver drops as a
  // plain WM_DROPFILES message; accepting both means a drag from Explorer always ends up here.
  DragAcceptFiles(hwnd_, TRUE);

  dpi_ = DpiForWindowSafe(hwnd_);
  return true;
}

void LauncherWindow::Destroy() {
  if (dropTarget_ != nullptr) {
    dropTarget_->Detach();
    dropTarget_->Release();
    dropTarget_ = nullptr;
  }
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kAnimationTimerId);
    RemoveForegroundWatch();
    RemoveInputWatch();
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  surface_.Release();
  iconBitmaps_.clear();
  open_ = false;
  phase_ = Phase::Hidden;
}

bool LauncherWindow::IsVisible() const {
  return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE;
}

void LauncherWindow::SetStyle(const Settings& settings, UINT dpi) {
  settings_ = settings;
  dpi_ = dpi;
  animationEnabled_ = settings.animationEnabled;
  // The slider runs 40..300 ms; the old 50..90 clamp silently capped every style at 90 ms, which
  // with the expo curve made the whole move finish in the first couple of frames.
  animationDuration_ = std::clamp(settings.animationDuration, 40, 300);
  closeOnOutsideClick_ = settings.closeOnOutsideClick;
  closeOnEscape_ = settings.closeOnEscape;
  closeAfter_ = settings.closeAfterLaunch;
  // These two live in the launcher, not in the metrics, but they are pure settings: read them here
  // so a fresh start honours them without waiting for an ApplySettings pass.
  actionsAtBottom_ = settings.launcherActionsPlacement != L"Top";
  pagerAtBottom_ = settings.pagerAtBottom;
  // The screen on show belongs to the settings: after a restart the shutter opens where it was.
  if (!open_) {
    page_ = std::clamp(settings.launcherPage, 0,
                       std::max(0, std::clamp(settings.launcherPageCount, 1, 9) - 1));
    scroll_ = 0;
  }
  // Changing the row typography or the pager while the shutter is open has to resize it, not just
  // repaint it: the strip lives in the window above the panel, so the window itself must grow.
  if (open_ && hwnd_ != nullptr) PostMessageW(hwnd_, kRelayoutMessage, 0, 0);
}

void LauncherWindow::SetItems(std::vector<LauncherItem> items) {
  // A handover is a refresh (the same entries, maybe reordered), an edit of the screen on show
  // (rows added or removed) or another screen's list. A refresh or an edit must not move the view -
  // the rows change, the shutter stays where the eye left it - and only a different screen starts
  // at the top. An edit used to count as "another screen" because the row count changed, so
  // removing an item at the foot of the list threw the whole list back to the first row.
  std::vector<std::wstring> before;
  std::vector<std::wstring> after;
  before.reserve(items_.size());
  after.reserve(items.size());
  for (const auto& item : items_) before.push_back(item.name);
  for (const auto& item : items) after.push_back(item.name);
  std::sort(before.begin(), before.end());
  std::sort(after.begin(), after.end());
  // Sorted, an edit leaves one list still inside the other: a removal drops rows, an add gains
  // them. Equal lists (a refresh or a reorder) are inside each other too.
  const bool removedRows = std::includes(before.begin(), before.end(), after.begin(), after.end());
  const bool addedRows = std::includes(after.begin(), after.end(), before.begin(), before.end());
  const bool sameScreen = removedRows || addedRows;
  items_ = std::move(items);
  // The screen belongs to the settings, not to the list: a screen can be empty and still be the one
  // on show, so the number is only clamped here and never reset.
  page_ = std::clamp(page_, 0, std::max(0, std::clamp(settings_.launcherPageCount, 1, 9) - 1));
  // The background icon/broken refresh can hand over the same list in the middle of a drag. Zeroing
  // the scroll there threw the row in hand out of view (it is placed by pixels), so a drag keeps it.
  if (!(dragPending_ && dragMoved_) && !sameScreen) {
    if (logger_ != nullptr && scroll_ != 0) {
      logger_(L"Shutter: list handed over - scroll " + std::to_wstring(scroll_) + L" reset to 0.");
    }
    scroll_ = 0;
  } else if (logger_ != nullptr && sameScreen && before.size() != after.size() && scroll_ != 0) {
    logger_(L"Shutter: list handed over - scroll " + std::to_wstring(scroll_) + L" kept (edit).");
  }
  ClampScroll();
  pagerHover_ = false;
  pagerHoverIndex_ = -1;
  // The armed row belongs to the old list: after a removal the indices have shifted.
  armedIndex_ = -1;
  minusPressedIndex_ = -1;
  minusHover_ = false;
  if (iconBitmaps_.size() > 512) iconBitmaps_.clear();
  if (selectedIndex_ >= static_cast<int>(items_.size())) {
    selectedIndex_ = items_.empty() ? -1 : static_cast<int>(items_.size()) - 1;
  }
  ClampScroll();
  if (open_ && hwnd_ != nullptr) PostMessageW(hwnd_, kRelayoutMessage, 0, 0);
  if (!open_) WarmIcons();
  Repaint();
}

void LauncherWindow::WarmIcons() {
  if (icons_ == nullptr) return;
  const int size = std::max(Scale(std::clamp(settings_.launcherItemIconSize, 16, 96), dpi_),
                            Scale(32, dpi_));
  for (const LauncherItem& item : items_) {
    if (item.iconPath.empty()) continue;
    icons_->Get(item.iconPath, item.iconIndex, size);
  }
}

void LauncherWindow::RelayoutNow() { ResizeToContent(); }

void LauncherWindow::ResizeToContent() {
  if (!open_ || hwnd_ == nullptr) return;
  // A bead in hand previews the screen that would slide into this slot on every crossing, and a
  // different screen has a different number of rows. Resizing here would move the bead strip under
  // the pointer, which then reads as another slot, previews again... the window shook itself.
  // The preview rides inside the size the shutter already has; FinishBeadDrag settles it.
  if (beadDragFrom_ >= 0) {
    Repaint();
    return;
  }
  const SIZE size = PanelSize();
  // The bead strip sits outside the panel rect, so a screens change leaves PanelSize untouched.
  // Without the band in this test the window keeps its old strip height: the preview hangs in the
  // air with one screen, and clips the beads as soon as there are two.
  const int pagerExtra = std::clamp(settings_.launcherPageCount, 1, 9) > 1 ? PagerExtraPx(settings_, dpi_) : 0;
  if (size.cx == panelWidth_ && size.cy == panelHeight_ && pagerExtra == pagerExtra_) {
    Repaint();
    return;
  }
  panelWidth_ = size.cx;
  panelHeight_ = size.cy;

  RECT panel{};
  if (cornerAnchor_) {
    panel = CornerRect();
  } else if (anchorValid_) {
    // Same anchor point, same taskbar edge, new size: the shutter stays centred on its icon even
    // when the width changes, which is the whole point of re-measuring instead of re-showing.
    panel = PanelRectAt(anchorPoint_, panelWidth_, panelHeight_);
  } else {
    // No anchor recorded (the panel was never unrolled by us): keep the centre it has now and grow
    // around it, so a width change cannot slide it sideways.
    RECT window{};
    if (!GetWindowRect(hwnd_, &window)) return;
    const int padding = Scale(12, dpi_);
    const int centre = (window.left + window.right) / 2;
    panel = RECT{centre - panelWidth_ / 2, window.bottom - padding - panelHeight_,
                 centre - panelWidth_ / 2 + panelWidth_, window.bottom - padding};
  }

  unroll_ = false;
  PlaceWindow(panel);
  Repaint();
}

void LauncherWindow::ClampScroll() {
  const Metrics metrics = ComputeMetrics();
  const int before = scroll_;
  scroll_ = std::min(std::max(scroll_, 0), metrics.scrollMax);
  if (before != scroll_ && logger_ != nullptr) {
    logger_(L"Shutter: scroll clamped " + std::to_wstring(before) + L" -> " +
            std::to_wstring(scroll_) + L" (max " + std::to_wstring(metrics.scrollMax) +
            L", rows " + std::to_wstring(items_.size()) + L", per page " +
            std::to_wstring(metrics.rowsPerPage) + L").");
  }
}

// How far the row in hand sits from where it was picked up, in rows: the pointer travel plus the
// notches the wheel added, kept inside the list so nothing lands past the last row.
float LauncherWindow::DragProgressRows() const {
  const Metrics metrics = ComputeMetrics();
  const float rowH = static_cast<float>(std::max(1, metrics.rowHeight));
  const float limit = static_cast<float>(std::max(0, static_cast<int>(items_.size()) - 1));
  // The row hangs off the pointer, so the slot under the hand is pointer travel plus however far the
  // list has scrolled since the row was taken. The wheel itself never moves the row.
  const float pointer = static_cast<float>(dragPointerY_ - dragOriginY_) / rowH;
  const float scrolled = static_cast<float>(scroll_ - dragScrollOrigin_) / rowH;
  return std::clamp(pointer + scrolled, -limit, limit);
}

void LauncherWindow::ApplyActionsPlacement(const std::wstring& placement) {
  actionsAtBottom_ = placement != L"Top";
}

void LauncherWindow::ApplyPagerPlacement(bool atBottom) {
  if (pagerAtBottom_ == atBottom) return;
  pagerAtBottom_ = atBottom;
  if (hwnd_ == nullptr) return;
  // Re-measure and re-place: the strip eats the same height either way, but the panel slides to the
  // top of the window when the beads move to its foot.
  SetStyle(settings_, dpi_);
  ClampScroll();
  if (logger_) {
    logger_(atBottom ? L"Pager: beads now sit under the command buttons."
                     : L"Pager: beads float above the shutter.");
  }
}

void LauncherWindow::StartThumbBend(int direction) {
  if (hwnd_ == nullptr) return;
  thumbBendDir_ = direction;
  thumbBendOn_ = true;
  thumbBendStarted_ = GetTickCount64();
  if (logger_) {
    logger_(direction < 0 ? L"Shutter: scroll thumb flexed at the top."
                          : L"Shutter: scroll thumb flexed at the bottom.");
  }
  SetTimer(hwnd_, kThumbBendTimerId, 16, nullptr);
}

void LauncherWindow::AdvanceThumbBend() {
  const ULONGLONG now = GetTickCount64();
  const float t = static_cast<float>(now - thumbBendStarted_) / kThumbBendMs;
  if (t >= 1.0f) {
    thumbBend_ = 0.0f;
    thumbBendOn_ = false;
    KillTimer(hwnd_, kThumbBendTimerId);
  } else {
    // Fast push, soft return: one smooth arc over the whole duration.
    thumbBend_ = std::sin(t * 3.14159265f);
  }
  Repaint();
}

void LauncherWindow::PreviewOpenAnimation() {
  if (hwnd_ == nullptr || !open_ || !IsVisible()) return;
  if (!animationEnabled_) return;
  phase_ = Phase::Opening;
  StartAnimation(true);
}

void LauncherWindow::ApplyActionOrder(const std::wstring& order) {
  // "Add,Refresh,Exit,Settings" in any order; anything unknown keeps the current slot.
  static const std::pair<const wchar_t*, int> kNames[] = {
      {L"Add", 0}, {L"Refresh", 1}, {L"Settings", 2}, {L"Exit", 3}};
  bool seen[4] = {false, false, false, false};
  int next = 0;
  size_t start = 0;
  while (start <= order.size() && next < 4) {
    const size_t comma = order.find(L',', start);
    const std::wstring token = order.substr(start, comma == std::wstring::npos ? std::wstring::npos
                                                                              : comma - start);
    for (const auto& entry : kNames) {
      if (token != entry.first || seen[entry.second]) continue;
      actionOrder_[next++] = entry.second;
      seen[entry.second] = true;
      break;
    }
    if (comma == std::wstring::npos) break;
    start = comma + 1;
  }
  for (int i = 0; i < 4 && next < 4; ++i) {   // fill whatever the string left out
    if (seen[i]) continue;
    actionOrder_[next++] = i;
  }
}

LauncherWindow::Metrics LauncherWindow::ComputeMetrics() const {
  Metrics m;
  m.scale = static_cast<float>(dpi_) / 96.0f;
  m.padding = Scale(12, dpi_);
  const int iconLogical = std::clamp(settings_.launcherItemIconSize, 16, 96);
  const int fontLogical = std::clamp(settings_.launcherItemFontSize, 11, 26);
  // The row has to hold the icon and a line of text with a little breathing room; grow it with
  // whichever the user made bigger.
  m.rowHeight = Scale(std::max(iconLogical + 16, fontLogical * 2 + 10), dpi_);
  m.iconSize = Scale(iconLogical, dpi_);
  m.verticalPad = Scale(6, dpi_);
  // One bar of four equal cells, exactly as tall as an item row.
  m.actionsHeight = m.rowHeight;
  const int gap = Scale(6, dpi_);

  // Screens: the count comes from the settings, not from the list, so an empty screen can exist and
  // hold nothing until the user drops something on it. The rows that fit decide whether this screen
  // scrolls; screens never share items.
  const int base = m.verticalPad * 2 + m.actionsHeight + gap;
  m.rowsPerPage = std::max(1, (panelHeight_ - base) / std::max(1, m.rowHeight));
  const int count = static_cast<int>(items_.size());
  m.pageCount = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));
  m.page = std::clamp(page_, 0, m.pageCount - 1);
  m.pagerVisible = m.pageCount > 1;

  const int pagerExtra = m.pagerVisible ? PagerExtraPx(settings_, dpi_) : 0;
  m.panelLeft = m.padding;
  // Beads above the shutter: the card is pushed down by the strip's band. Beads at its foot: the
  // card starts at the top and grows over that band, so the strip sits inside the glass.
  m.panelTop = m.padding + (pagerAtBottom_ ? 0 : pagerExtra);
  m.panelRight = m.padding + panelWidth_;
  m.panelBottom = m.panelTop + panelHeight_ + (pagerAtBottom_ ? pagerExtra : 0);
  const int stripHeight = Scale(kPagerStripLogical, dpi_);
  m.pagerLeft = m.panelLeft;
  m.pagerRight = m.panelRight;
  if (pagerAtBottom_) {
    // Inside the card, under the four command buttons, with the same gap to the card edge.
    m.pagerBottom = m.panelTop + panelHeight_ + pagerExtra - Scale(kPagerGapLogical, dpi_);
    m.pagerTop = m.pagerBottom - stripHeight;
  } else {
    m.pagerTop = m.padding;
    m.pagerBottom = m.padding + stripHeight;
  }
  const int bandSlack = m.rowHeight / 2;
  m.pagerBand = pagerAtBottom_
                    ? RECT{0, m.pagerTop - Scale(4, dpi_), m.panelRight, m.panelBottom}
                    : RECT{0, 0, m.panelRight, m.panelTop + bandSlack};
  // The list keeps its own height either way; the strip's band is not list space.
  m.listTop = m.panelTop + m.verticalPad;
  m.listBottom = m.panelTop + panelHeight_ - m.verticalPad;
  m.actionsTop = actionsAtBottom_ ? m.listBottom - m.actionsHeight : m.listTop;
  m.rowsTop = actionsAtBottom_ ? m.listTop : m.listTop + m.actionsHeight + gap;
  m.rowsBottom = actionsAtBottom_ ? m.listBottom - m.actionsHeight - gap : m.listBottom;
  m.contentHeight = count * m.rowHeight;
  // A screen with more rows than fit scrolls inside itself, the way the list always did; the pager
  // is for switching screens, not for walking through one long list.
  const int viewport = std::max(1, m.rowsBottom - m.rowsTop);
  m.scrollMax = std::max(0, m.contentHeight - viewport);
  // Rows stop short of the scroll bar by the whole gutter: the bar itself, the halo it casts round
  // it, and a clear channel of air between that halo and the row's hover fill. With a flat 6 px
  // inset the highlight ran under the bar and there was no air at all.
  m.contentRight = m.panelRight - ScrollGutter(settings_, m.scale, dpi_, m.scrollMax > 0);
  return m;
}

void LauncherWindow::EnsureSurface() {
  if (hwnd_ == nullptr) return;
  const int padding = Scale(12, dpi_);
  const Metrics metrics = ComputeMetrics();
  const int pagerExtra = metrics.pagerVisible ? PagerExtraPx(settings_, dpi_) : 0;
  surface_.Reset(hwnd_, panelWidth_ + padding * 2, panelHeight_ + padding * 2 + pagerExtra);
}

namespace {

// Width of a single line of text in DIPs, independent of any render target, so the panel can be
// sized before it is drawn.
float MeasureLabelWidth(const wchar_t* family, const std::wstring& text, float sizeDip,
                        int weight) {
  IDWriteTextFormat* format = Gfx::FormatFamily(family, sizeDip, weight, 0);
  IDWriteFactory* factory = Gfx::DWrite();
  if (format == nullptr || factory == nullptr) return 0.0f;
  IDWriteTextLayout* layout = nullptr;
  float width = 0.0f;
  if (SUCCEEDED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                          4096.0f, 64.0f, &layout)) &&
      layout != nullptr) {
    DWRITE_TEXT_METRICS metrics{};
    if (SUCCEEDED(layout->GetMetrics(&metrics))) width = metrics.widthIncludingTrailingWhitespace;
    layout->Release();
  }
  return width;
}

}  // namespace

SIZE LauncherWindow::PanelSize() const {
  const int iconLogical = std::clamp(settings_.launcherItemIconSize, 16, 96);
  const int fontLogical = std::clamp(settings_.launcherItemFontSize, 11, 26);
  const int rowHeight = Scale(std::max(iconLogical + 16, fontLogical * 2 + 10), dpi_);
  const int verticalPad = Scale(6, dpi_);
  const int actionsHeight = rowHeight;
  const int gap = Scale(6, dpi_);
  // With no items the shutter shows a message above the four commands: reserve the room for it,
  // otherwise the bar is painted straight over the text.
  const int emptyHeader = items_.empty() ? Scale(46, dpi_) : 0;
  const int base = verticalPad * 2 + actionsHeight + gap;
  const int maxHeight = Scale(settings_.launcherMaxHeight, dpi_);
  // The panel must never be narrower than a readable 220 DIP, and it grows past that when a name
  // and its icon need the room: a clipped label defeats the point of the list.
  const float s = static_cast<float>(dpi_) / 96.0f;
  int needed = 0;
  for (const LauncherItem& item : items_) {
    const wchar_t* itemFamily =
        settings_.launcherItemFontFamily.empty() ? nullptr : settings_.launcherItemFontFamily.c_str();
    const float nameWidth =
        MeasureLabelWidth(itemFamily, item.name, static_cast<float>(fontLogical) * s, 500);
    // 6 (row inset) + 10 + icon + 12 + name + 12 in logical pixels. A broken entry needs no extra
    // room now: its mark is a line through the name, not a tag beside it.
    const float rowWidth = (6.0f + 10.0f + static_cast<float>(iconLogical) + 12.0f) * s + nameWidth +
                           12.0f * s;
    needed = std::max(needed, static_cast<int>(std::ceil(rowWidth)));
  }

  SIZE size{};
  // The configured width is a floor, not a target: a long name wins and the panel widens for it.
  size.cx = std::max(Scale(std::clamp(settings_.launcherWidth, 160, 600), dpi_), needed);
  size.cx = std::min(static_cast<int>(size.cx), Scale(720, dpi_));

  // Pages: the list no longer slides, so the panel either holds every row or shows a full page.
  const int rows = static_cast<int>(items_.size());
  const int rowsPerPage = std::max(1, (maxHeight - base) / std::max(1, rowHeight));
  if (items_.empty()) {
    // Nothing to list, but the panel still takes the height that was asked for: with a short
    // placeholder the height setting looked dead in the live preview, because every value from
    // 160 to 1200 drew the same little bar.
    size.cy = maxHeight;
  } else if (rows > rowsPerPage) {
    size.cy = maxHeight;
  } else {
    size.cy = std::clamp(base + rows * rowHeight + emptyHeader, Scale(64, dpi_), maxHeight);
  }
  // A panel taller than the work area it opens into would be placed off the top of the screen and
  // clip its own command card. Every show path records the area first, so the cut is exact.
  if (screenWork_.bottom > screenWork_.top) {
    const int band =
        std::clamp(settings_.launcherPageCount, 1, 9) > 1 ? PagerExtraPx(settings_, dpi_) : 0;
    // The placement adds a Scale(18) margin plus a Scale(12) padding around the panel, and the
    // bead band grows above it: all of that has to fit inside the work area too.
    const int room = (screenWork_.bottom - screenWork_.top) - Scale(30, dpi_) - band;
    if (room > Scale(64, dpi_)) size.cy = std::min(static_cast<int>(size.cy), room);
  }
  return size;
}

void LauncherWindow::PlaceWindow(const RECT& panelRect) {
  const int padding = Scale(12, dpi_);
  // The pager lives above the panel inside the same layered surface: the panel rect stays the
  // taskbar-anchored rectangle, and the window simply grows upward for the strip.
  const int iconLogical = std::clamp(settings_.launcherItemIconSize, 16, 96);
  const int fontLogical = std::clamp(settings_.launcherItemFontSize, 11, 26);
  const int rowHeight = Scale(std::max(iconLogical + 16, fontLogical * 2 + 10), dpi_);
  const int base = Scale(6, dpi_) * 2 + rowHeight + Scale(6, dpi_);
  const int rowsPerPage = std::max(1, (Scale(settings_.launcherMaxHeight, dpi_) - base) / std::max(1, rowHeight));
  const int pagerExtra = std::clamp(settings_.launcherPageCount, 1, 9) > 1 ? PagerExtraPx(settings_, dpi_) : 0;
  const RECT windowRect{panelRect.left - padding, panelRect.top - padding - pagerExtra,
                        panelRect.right + padding, panelRect.bottom + padding};
  panelOrigin_.x = windowRect.left;
  panelOrigin_.y = windowRect.top;

  const int width = windowRect.right - windowRect.left;
  const int height = windowRect.bottom - windowRect.top;
  if (pagerExtra != pagerExtra_) {
    pagerExtra_ = pagerExtra;
    if (logger_) {
      logger_(L"Pager: strip band " + std::to_wstring(pagerExtra) + L" px, window " +
              std::to_wstring(width) + L"x" + std::to_wstring(height) + L" at " +
              std::to_wstring(windowRect.left) + L"," + std::to_wstring(windowRect.top) + L".");
    }
  }
  const bool resized = surface_.Width() != width || surface_.Height() != height;
  surface_.Reset(hwnd_, width, height);
  if (resized) iconBitmaps_.clear();

  SetWindowPos(hwnd_, HWND_TOPMOST, windowRect.left, windowRect.top, width, height,
               SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
  if (passiveOpen_ || previewMode_) {
    // A drag is in flight, or the panel is a live preview beside the settings window: appearing is
    // all it may do, the foreground stays where the user is working.
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  } else if (focusAnchor_ != nullptr && IsWindow(focusAnchor_)) {
    // Never ask for the foreground here. A freshly launched copy (the pinned shortcut, the Start
    // menu, a second instance forwarding --show) is started by the shell with the foreground lock
    // somewhere else, so SetForegroundWindow is refused - and Windows answers a refused foreground
    // request by flashing the taskbar button. The panel does not need the foreground at all: it is
    // shown without activating, and outside clicks are caught by the input hook.
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetFocus(hwnd_);
  } else {
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    ForceForeground(hwnd_);
    LogForeground(L"launcher show (forced)", GetForegroundWindow() == hwnd_);
  }
  passiveOpen_ = false;
  InstallForegroundWatch();
  InstallInputWatch();

  scroll_ = 0;
  hoverIndex_ = -1;
  selectedIndex_ = -1;   // nothing is active until the pointer or the keyboard picks a row
  open_ = true;
}

void LauncherWindow::WarmUp(const Settings& settings, UINT dpi) {
  if (hwnd_ == nullptr) return;
  dpi_ = dpi;
  SetStyle(settings, dpi);
  // PanelSize() builds the text formats and measures every label with the embedded MiSans faces.
  const SIZE size = PanelSize();
  panelWidth_ = size.cx;
  panelHeight_ = size.cy;
  // The expensive part is the first paint: it creates the Direct2D device, the layered bitmap and
  // uploads the whole surface, ~150 ms that the user used to wait for while the pointer was still
  // on the icon. Doing it once off-screen at start-up makes the first open as fast as the rest.
  const int padding = Scale(12, dpi_);
  const int iconLogical = std::clamp(settings_.launcherItemIconSize, 16, 96);
  const int fontLogical = std::clamp(settings_.launcherItemFontSize, 11, 26);
  const int rowHeight = Scale(std::max(iconLogical + 16, fontLogical * 2 + 10), dpi_);
  const int base = Scale(6, dpi_) * 2 + rowHeight + Scale(6, dpi_);
  const int rowsPerPage = std::max(1, (Scale(settings_.launcherMaxHeight, dpi_) - base) / std::max(1, rowHeight));
  const int pagerExtra = std::clamp(settings_.launcherPageCount, 1, 9) > 1 ? PagerExtraPx(settings_, dpi_) : 0;
  const int width = panelWidth_ + padding * 2;
  const int height = panelHeight_ + padding * 2 + pagerExtra;
  // This is the expensive step: creating the Direct2D device and the layered bitmap for the window.
  surface_.Reset(hwnd_, width, height);
  SetWindowPos(hwnd_, HWND_TOPMOST, -32000, -32000, width, height,
               SWP_NOACTIVATE | SWP_NOOWNERZORDER);
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  PaintNow();
  ShowWindow(hwnd_, SW_HIDE);
  open_ = false;
  phase_ = Phase::Hidden;
}

RECT LauncherWindow::CornerRect() const {
  const int margin = Scale(18, dpi_);
  const int left = cornerWork_.right - panelWidth_ - margin;
  const int top = cornerWork_.bottom - panelHeight_ - margin;
  return RECT{left, top, left + panelWidth_, top + panelHeight_};
}

void LauncherWindow::ShowPreviewAtCorner(const TaskbarMonitor& monitor, bool animate) {
  if (hwnd_ == nullptr) return;
  dpi_ = monitor.Dpi();
  cornerWork_ = monitor.WorkArea();
  screenWork_ = cornerWork_;
  const SIZE size = PanelSize();
  panelWidth_ = size.cx;
  panelHeight_ = size.cy;
  cornerAnchor_ = true;
  anchorValid_ = false;   // never taskbar-anchored: this is the settings preview
  unroll_ = false;
  PlaceWindow(CornerRect());
  if (animate && animationEnabled_) {
    StartAnimation(true);
  } else {
    phase_ = Phase::Open;
    animationProgress_ = 1.0f;
    Repaint();
  }
}

void LauncherWindow::ApplyOpenPage() {
  const int pages = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));
  const int target = settings_.keepLastPage ? std::clamp(page_, 0, pages - 1) : 0;
  if (target == page_) return;
  page_ = target;
  scroll_ = 0;
  selectedIndex_ = -1;
  // The caller answers by handing over the list for that screen.
  if (callbacks_.onPageChanged) callbacks_.onPageChanged(page_);
}

void LauncherWindow::ShowPanel(const TaskbarMonitor& monitor, bool animate) {
  if (hwnd_ == nullptr) return;
  ApplyOpenPage();
  dpi_ = monitor.Dpi();
  screenWork_ = monitor.WorkArea();
  const SIZE size = PanelSize();
  panelWidth_ = size.cx;
  panelHeight_ = size.cy;
  const RECT panelRect = monitor.LauncherRect(panelWidth_, panelHeight_);
  // This placement is not taskbar-anchored (it follows the floating tile or the monitor default),
  // so no icon anchor is recorded: a later re-measure keeps the centre instead, which is what the
  // fallback in ResizeToContent() does.
  anchorValid_ = false;
  cornerAnchor_ = false;
  unroll_ = false;
  PlaceWindow(panelRect);
  if (animate && animationEnabled_) {
    StartAnimation(true);
  } else {
    phase_ = Phase::Open;
    animationProgress_ = 1.0f;
    Repaint();
  }
}

void LauncherWindow::ShowAtTaskbarPoint(POINT screenPoint, const TaskbarMonitor& monitor,
                                        bool animate) {
  if (hwnd_ == nullptr) return;
  ApplyOpenPage();
  dpi_ = monitor.Dpi();
  screenWork_ = monitor.WorkArea();
  const SIZE size = PanelSize();
  panelWidth_ = size.cx;
  panelHeight_ = size.cy;

  // Remember where the panel belongs: every later re-measure keeps this anchor, otherwise changing
  // the width would slide the shutter off its icon.
  anchorPoint_ = screenPoint;
  anchorWork_ = monitor.WorkArea();
  anchorBar_ = monitor.Taskbar().rect;
  anchorEdge_ = monitor.Edge();
  anchorValid_ = true;
  cornerAnchor_ = false;

  unroll_ = true;  // shutter: reveal from the taskbar edge
  PlaceWindow(PanelRectAt(screenPoint, panelWidth_, panelHeight_));
  if (animate && animationEnabled_) {
    StartAnimation(true);
  } else {
    phase_ = Phase::Open;
    animationProgress_ = 1.0f;
    Repaint();
  }
}

RECT LauncherWindow::PanelRectAt(POINT screenPoint, int width, int height) const {
  return PanelRectFor(screenPoint, width, height, anchorWork_, anchorBar_, anchorEdge_, dpi_);
}


void LauncherWindow::StartAnimation(bool opening) {
  animationShownStart_ = GetTickCount64();
  phase_ = opening ? Phase::Opening : Phase::Closing;
  // Both directions start at the top of the curve. The old opening skipped a third of the
  // duration, so with a short duration the first painted frame was already ~90% open and the style
  // had nothing left to show.
  animationStart_ = GetTickCount64();
  animationProgress_ = opening ? 0.0f : 1.0f;
  SetTimer(hwnd_, kAnimationTimerId, 5, nullptr);
  Repaint();
}

void LauncherWindow::AnimationTick() {
  const ULONGLONG elapsed = GetTickCount64() - animationStart_;
  const float duration = static_cast<float>(std::max(60, animationDuration_));
  const float raw = std::min(1.0f, static_cast<float>(elapsed) / duration);

  if (phase_ == Phase::Opening) {
    animationProgress_ = StyleEase(settings_.launcherAnimation, raw);
    Repaint();
    if (raw >= 1.0f) {
      phase_ = Phase::Open;
      animationProgress_ = 1.0f;
      KillTimer(hwnd_, kAnimationTimerId);
      if (logger_) {
        logger_(L"Shutter: unrolled in " + std::to_wstring(GetTickCount64() - animationShownStart_) +
                L" ms (asked for " + std::to_wstring(animationDuration_) + L" ms, style " +
                settings_.launcherAnimation + L").");
      }
      Repaint();
    }
  } else if (phase_ == Phase::Closing) {
    animationProgress_ = 1.0f - EaseOutExpo(raw);
    Repaint();
    if (raw >= 1.0f) {
      KillTimer(hwnd_, kAnimationTimerId);
      HideImmediately();
      if (callbacks_.onClosed) callbacks_.onClosed();
    }
  } else {
    KillTimer(hwnd_, kAnimationTimerId);
  }
}

void LauncherWindow::InstallForegroundWatch() {
  if (foregroundHook_ != nullptr) return;
  g_watchOwner = this;
  foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                    ForegroundCallback, 0, 0, WINEVENT_OUTOFCONTEXT);
}

void LauncherWindow::RemoveForegroundWatch() {
  if (foregroundHook_ != nullptr) {
    UnhookWinEvent(foregroundHook_);
    foregroundHook_ = nullptr;
  }
  if (g_watchOwner == this) g_watchOwner = nullptr;
}

void LauncherWindow::InstallInputWatch() {
  // Hook the mouse and the keyboard only while the panel is open: a permanently installed
  // low-level hook would add latency to every mouse move on the desktop.
  if (mouseHook_ == nullptr) {
    g_inputOwner = this;
    g_pressedOutside = false;
    mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, nullptr, 0);
  }
  if (keyboardHook_ == nullptr) keyboardHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHookProc, nullptr, 0);
}

void LauncherWindow::RemoveInputWatch() {
  if (mouseHook_ != nullptr) {
    UnhookWindowsHookEx(mouseHook_);
    mouseHook_ = nullptr;
  }
  if (keyboardHook_ != nullptr) {
    UnhookWindowsHookEx(keyboardHook_);
    keyboardHook_ = nullptr;
  }
  if (g_inputOwner == this) g_inputOwner = nullptr;
  g_pressedOutside = false;
}

bool LauncherWindow::IsScreenPointOverWindow(POINT screenPoint) const {
  if (hwnd_ == nullptr || !IsWindowVisible(hwnd_)) return false;
  RECT rect{};
  if (!GetWindowRect(hwnd_, &rect)) return false;
  return screenPoint.x >= rect.left && screenPoint.x < rect.right && screenPoint.y >= rect.top &&
         screenPoint.y < rect.bottom;
}

bool LauncherWindow::IsScreenPointOverOwnProcess(POINT screenPoint) const {
  // A click on our own context menu or on the settings window is not "outside" in the sense the
  // user means, so it must not dismiss the panel.
  const HWND window = WindowFromPoint(screenPoint);
  if (window == nullptr) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  return pid == GetCurrentProcessId();
}

void LauncherWindow::AcceptDroppedPaths(std::vector<std::wstring> paths) {
  dragging_ = false;
  Repaint();
  if (logger_) logger_(L"Drop: " + std::to_wstring(paths.size()) + L" path(s) received.");
  if (!paths.empty() && callbacks_.onDrop) callbacks_.onDrop(std::move(paths));
}

void LauncherWindow::LogForeground(const wchar_t* where, BOOL ok) {
  if (logger_ == nullptr) return;
  logger_(std::wstring(L"Foreground: ") + where + (ok != FALSE ? L" ok" : L" REFUSED"));
}

void LauncherWindow::RequestOutsideClose() {
  if (hwnd_ == nullptr) return;
  PostMessageW(hwnd_, kOutsideInputMessage, 0, 0);
}

void LauncherWindow::RequestEscapeClose() {
  if (hwnd_ == nullptr) return;
  PostMessageW(hwnd_, kOutsideInputMessage, 1, 0);
}

void LauncherWindow::HideImmediately() {
  if (logger_) {
    logger_(L"Shutter: hidden (preview=" + std::to_wstring(previewMode_ ? 1 : 0) + L", corner=" +
            std::to_wstring(cornerAnchor_ ? 1 : 0) + L").");
  }
  if (hwnd_ == nullptr) return;
  KillTimer(hwnd_, kAnimationTimerId);
  KillTimer(hwnd_, kPageSlideTimerId);
  pageSlideOn_ = false;
  pageSlideOld_.clear();
  pageSlideOldScroll_ = 0;
  pageSlideHoldMs_ = -1;
  RemoveForegroundWatch();
  RemoveInputWatch();
  ShowWindow(hwnd_, SW_HIDE);
  // Handing the foreground back to the host is only needed while we still hold it. When the shutter
  // closed because the user clicked somewhere else, Windows has already given the foreground away;
  // asking for it again is a background call that Windows refuses - and it answers by flashing the
  // taskbar button, which reads as "the app wants attention".
  if (focusAnchor_ != nullptr && IsWindow(focusAnchor_)) {
    const HWND foreground = GetForegroundWindow();
    DWORD owner = 0;
    if (foreground != nullptr) GetWindowThreadProcessId(foreground, &owner);
    const bool weStillOwnIt = owner == GetCurrentProcessId();
    if (weStillOwnIt) SetForegroundWindow(focusAnchor_);
  }
  open_ = false;
  phase_ = Phase::Hidden;
  animationProgress_ = 1.0f;
  hoverIndex_ = -1;
  dragging_ = false;
  // The menu belongs to this opening of the shutter: leaving the flag set drew it again the next
  // time the shutter opened, which looked like the right-click menu had got stuck.
  menuOpen_ = false;
  actionHover_ = -1;
  // The add sheet belongs to this opening of the shutter too.
  addSheetOpen_ = false;
  addSheetHover_ = -1;
  addSheetPressed_ = -1;
  armedIndex_ = -1;
  minusPressedIndex_ = -1;
  minusHover_ = false;
}

void LauncherWindow::Close(bool animate) {
  if (hwnd_ == nullptr || !open_) return;
  if (phase_ == Phase::Closing) return;
  if (animate && animationEnabled_) {
    StartAnimation(false);
  } else {
    HideImmediately();
    if (callbacks_.onClosed) callbacks_.onClosed();
  }
}

void LauncherWindow::Repaint() {
  if (hwnd_ == nullptr || !IsVisible()) return;
  // Coalesce: a slider being dragged fires this many times per frame, and each paint is a full
  // redraw plus a layered blit. One paint per turn of the message loop keeps the drag smooth.
  if (repaintPosted_) return;
  repaintPosted_ = true;
  PostMessageW(hwnd_, kRepaintMessage, 0, 0);
}

void LauncherWindow::ActionButtons(const Metrics& metrics, RECT out[4]) const {
  const RECT card = ActionsCardRect(metrics);
  // One segmented bar: four cells of equal width, no gaps - hairlines separate them when drawn.
  const int width = card.right - card.left;
  for (int cell = 0; cell < 4; ++cell) {
    const int left = card.left + (width * cell) / 4;
    const int right = card.left + (width * (cell + 1)) / 4;
    out[cell] = RECT{left, card.top, right, card.bottom};
  }
}

int LauncherWindow::ActionAt(POINT client) const {
  const Metrics metrics = ComputeMetrics();
  RECT cells[4];
  ActionButtons(metrics, cells);
  for (int cell = 0; cell < 4; ++cell) {
    if (PtInRect(&cells[cell], client)) return actionOrder_[cell];
  }
  return -1;
}

RECT LauncherWindow::ActionsCardRect(const Metrics& metrics) const {
  // The bar is fixed inside the panel now: pages own the rows above (or below) it, so the four
  // commands never slide away with the list and every page keeps them in reach.
  const int inset = Scale(6, dpi_);
  return RECT{metrics.panelLeft + inset, metrics.actionsTop, metrics.contentRight,
              metrics.actionsTop + metrics.actionsHeight};
}

void LauncherWindow::AddSheetRows(const Metrics& metrics, RECT out[3]) const {
  RECT cells[4];
  ActionButtons(metrics, cells);
  int plusCell = 0;
  for (int cell = 0; cell < 4; ++cell) {
    if (actionOrder_[cell] == 0) plusCell = cell;   // the cell that carries the "+"
  }
  const RECT plus = cells[plusCell];
  const int inset = Scale(6, dpi_);
  const int gap = Scale(6, dpi_);
  // The sheet opens away from the bar: upwards while the bar sits at the foot of the shutter,
  // downwards when the card has been dragged to the top.
  const bool openUp = (plus.top + plus.bottom) / 2 > (metrics.panelTop + metrics.panelBottom) / 2;
  const int room = openUp ? plus.top - gap - (metrics.panelTop + inset)
                          : (metrics.panelBottom - inset) - (plus.bottom + gap);
  const int square = plus.right - plus.left;             // rows are square: the sheet is as wide as +
  const int rowHeight = std::clamp(room / kAddSheetRows, 0, square);
  const int top = openUp ? plus.top - gap - rowHeight * kAddSheetRows : plus.bottom + gap;
  for (int i = 0; i < kAddSheetRows; ++i) {
    out[i] = RECT{plus.left, top + i * rowHeight, plus.right, top + (i + 1) * rowHeight};
  }
}

RECT LauncherWindow::AddSheetRect(const Metrics& metrics) const {
  RECT rows[kAddSheetRows];
  AddSheetRows(metrics, rows);
  return RECT{rows[0].left, rows[0].top, rows[kAddSheetRows - 1].right,
              rows[kAddSheetRows - 1].bottom};
}

int LauncherWindow::AddSheetItemAt(POINT client) const {
  if (!addSheetOpen_) return -1;
  RECT rows[kAddSheetRows];
  AddSheetRows(ComputeMetrics(), rows);
  for (int i = 0; i < kAddSheetRows; ++i) {
    if (PtInRect(&rows[i], client)) return i;
  }
  return -1;
}

void LauncherWindow::OpenAddSheet() {
  addSheetOpen_ = true;
  addSheetHover_ = -1;
  addSheetPressed_ = -1;
  if (logger_) logger_(L"Strip: add menu opened.");
  Repaint();
}

void LauncherWindow::CloseAddSheet(bool repaint) {
  if (!addSheetOpen_ && addSheetHover_ < 0 && addSheetPressed_ < 0) return;
  addSheetOpen_ = false;
  addSheetHover_ = -1;
  addSheetPressed_ = -1;
  if (repaint) Repaint();
}

void LauncherWindow::PaintAddSheet(ID2D1RenderTarget* rt, const Metrics& metrics) {
  RECT rows[kAddSheetRows];
  AddSheetRows(metrics, rows);
  const RECT bounds = AddSheetRect(metrics);
  if (bounds.bottom <= bounds.top || bounds.right <= bounds.left) return;
  const float s = metrics.scale;
  const ThemePalette& palette = Theme::Instance().Palette();
  const D2D1_RECT_F sheet = D2D1::RectF(static_cast<float>(bounds.left),
                                        static_cast<float>(bounds.top),
                                        static_cast<float>(bounds.right),
                                        static_cast<float>(bounds.bottom));
  const float width = sheet.right - sheet.left;
  const float radius = std::min(static_cast<float>(std::clamp(settings_.cornerRadius, 6, 28)) * s,
                                std::min(width, (sheet.bottom - sheet.top) / 2.0f));
  // The same glass as the shutter, a shade lighter so the sheet reads as a layer above the rows it
  // covers - and opaque, so the item icons behind it cannot ghost through the sheet's own icons.
  const ColorF lift = palette.dark ? ColorF{1, 1, 1, 1} : ColorF{0, 0, 0, 1};
  const ColorF fill = MixColors(Rgba(palette.surface, 1.0f), lift, palette.dark ? 0.075f : 0.035f);
  DrawSoftGlow(rt, sheet, radius, 7.0f * s, SetAlpha(ColorF{0, 0, 0, 1}, 0.42f), 6);
  FillRoundRect(rt, sheet, radius, fill);
  StrokeRoundRect(rt, D2D1::RectF(sheet.left + 0.5f, sheet.top + 0.5f, sheet.right - 0.5f,
                                  sheet.bottom - 0.5f),
                  radius, SetAlpha(Rgba(palette.border, 1.0f), palette.dark ? 0.95f : 0.85f), 1.0f);
  const float rowHeight = static_cast<float>(rows[0].bottom - rows[0].top);
  const float iconSide =
      std::min(static_cast<float>(std::clamp(settings_.launcherItemIconSize / 2, 14, 24)) * s,
               rowHeight - 10.0f * s);
  IDWriteTextFormat* glyph = Gfx::FormatFamily(L"Segoe Fluent Icons", iconSide, 400, 1);
  if (glyph == nullptr) glyph = Gfx::FormatFamily(L"Segoe MDL2 Assets", iconSide, 400, 1);
  for (int i = 0; i < kAddSheetRows; ++i) {
    const D2D1_RECT_F box = D2D1::RectF(static_cast<float>(rows[i].left),
                                        static_cast<float>(rows[i].top),
                                        static_cast<float>(rows[i].right),
                                        static_cast<float>(rows[i].bottom));
    const bool hovered = i == addSheetHover_;
    const bool pressed = i == addSheetPressed_;
    if (hovered || pressed) {
      // The same chip the command rail shows under the pointer, inset from the sheet's edge.
      const float chipInset = 3.0f * s;
      const D2D1_RECT_F chip = D2D1::RectF(box.left + chipInset, box.top + chipInset,
                                           box.right - chipInset, box.bottom - chipInset);
      FillRoundRect(rt, chip, 9.0f * s,
                    Rgba(Theme::Instance().Accent(), pressed ? 0.26f : 0.18f));
    }
    if (glyph != nullptr) {
      DrawLabel(rt, kAddSheetGlyphs[i], glyph, box,
                hovered || pressed ? Rgba(palette.text, 1.0f) : Rgba(palette.textMuted, 0.92f));
    }
  }
}

void LauncherWindow::PaintNow() {
  repaintPosted_ = false;
  if (hwnd_ == nullptr || !IsVisible()) return;
  if (surface_.Width() == 0) return;
  if (!surface_.BeginDraw()) return;

  ID2D1RenderTarget* rt = surface_.Target();
  const Metrics metrics = ComputeMetrics();

  const bool animating = animationEnabled_ && phase_ != Phase::Open && phase_ != Phase::Hidden;
  const float t = animating ? animationProgress_ : 1.0f;

  const float bottom = static_cast<float>(metrics.panelBottom);
  const float panelHeight = bottom - static_cast<float>(metrics.panelTop);
  const D2D1_POINT_2F hinge = D2D1::Point2F(
      (static_cast<float>(metrics.panelLeft) + static_cast<float>(metrics.panelRight)) / 2.0f,
      bottom);

  // Four ways to appear, each with a matching departure because the same curve runs backwards on
  // close. The style comes from the settings; "Curtain" is the original unroll from the taskbar.
  const std::wstring& style = settings_.launcherAnimation;
  bool clipped = false;
  float fadeFrom = 0.45f;
  if (animating && style == L"Slide") {
    const float dy = (1.0f - t) * (panelHeight + static_cast<float>(Scale(18, dpi_)));
    rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, dy));
    fadeFrom = 0.1f;
  } else if (animating && style == L"Pop") {
    // Grows out of the taskbar edge; the expo curve is what makes it snap rather than swell.
    const float scale = 0.88f + 0.12f * t;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, hinge));
    fadeFrom = 0.35f;
  } else if (animating && style == L"Spring") {
    // Overshoot: the panel grows past its size and settles back, all anchored at the taskbar edge.
    const float overshoot = std::sin(t * 3.14159265f) * 0.05f;
    const float scale = 0.90f + 0.10f * t + overshoot;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, hinge));
    fadeFrom = 0.0f;
  } else if (animating && style == L"Bloom") {
    // Opens from its own centre: a soft scale with a long fade, so it reads as a bloom.
    const D2D1_POINT_2F centre = D2D1::Point2F(
        (static_cast<float>(metrics.panelLeft) + static_cast<float>(metrics.panelRight)) / 2.0f,
        (static_cast<float>(metrics.panelTop) + bottom) / 2.0f);
    const float scale = 0.90f + 0.10f * t;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, centre));
    fadeFrom = 0.0f;
  } else if (animating && style == L"Glide") {
    // Rises and fades together: the quickest to read, no clipping involved.
    const float dy = (1.0f - t) * static_cast<float>(Scale(26, dpi_));
    const float scale = 0.985f + 0.015f * t;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, hinge) *
                     D2D1::Matrix3x2F::Translation(0.0f, dy));
    fadeFrom = 0.0f;
  } else if (animating && style == L"Fade") {
    const float scale = 0.975f + 0.025f * t;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, hinge));
    fadeFrom = 0.0f;
  } else if (animating && (unroll_ || style == L"Curtain")) {
    // Start most of the way open: the curtain is a settle, not a roll.
    const float visible = panelHeight * (0.14f + 0.86f * t);
    rt->PushAxisAlignedClip(
        D2D1::RectF(0.0f, bottom - visible, static_cast<float>(surface_.Width()), bottom),
        D2D1_ANTIALIAS_MODE_ALIASED);
    clipped = true;
    fadeFrom = 0.45f;
  } else if (animating) {
    const float scale = 0.985f + 0.015f * t;
    const float dy = (1.0f - t) * static_cast<float>(Scale(8, dpi_));
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, hinge) *
                     D2D1::Matrix3x2F::Translation(0.0f, dy));
  }

  Paint();

  if (clipped) rt->PopAxisAlignedClip();
  rt->SetTransform(D2D1::Matrix3x2F::Identity());
  const float fade = fadeFrom + (1.0f - fadeFrom) * t;
  const BYTE alpha = animating ? static_cast<BYTE>(std::lround(255.0f * fade)) : 255;
  surface_.EndDraw(alpha);
}

void LauncherWindow::Paint() {
  ID2D1RenderTarget* rt = surface_.Target();
  const ThemePalette& palette = Theme::Instance().Palette();
  const Metrics metrics = ComputeMetrics();
  const float s = metrics.scale;

  const D2D1_RECT_F panel = D2D1::RectF(static_cast<float>(metrics.panelLeft),
                                        static_cast<float>(metrics.panelTop),
                                        static_cast<float>(metrics.panelRight),
                                        static_cast<float>(metrics.panelBottom));
  const float radius = std::min(static_cast<float>(settings_.cornerRadius) * s,
                                (panel.bottom - panel.top) / 2.0f);

  // Soft drop shadow, drawn inside the padded window.
  DrawSoftGlow(rt, panel, radius, static_cast<float>(metrics.padding) * 0.8f,
               SetAlpha(ColorF{0, 0, 0, 1}, 0.5f), 8);

  // Accent glow: the same ring the floating tile wears, so the Appearance setting has something to
  // show on the shutter - and the live preview can demonstrate it.
  if (settings_.glowEnabled && settings_.glowIntensity > 0.01) {
    const float intensity = static_cast<float>(std::clamp(settings_.glowIntensity, 0.0, 1.0));
    const ColorF accent = Rgba(Theme::Instance().Accent(), 1.0f);
    DrawSoftGlow(rt, panel, radius, static_cast<float>(metrics.padding) * 0.55f,
                 SetAlpha(accent, 0.55f * intensity), 6);
  }

  const float transparency = static_cast<float>(settings_.transparency);
  const ColorF background = Rgba(palette.surface, palette.dark ? 0.94f * transparency
                                                                : 0.97f * transparency);
  FillRoundRect(rt, panel, radius, background);
  StrokeRoundRect(rt, D2D1::RectF(panel.left + 0.5f, panel.top + 0.5f, panel.right - 0.5f,
                                  panel.bottom - 0.5f),
                  radius, SetAlpha(Rgba(palette.border, 1.0f), palette.dark ? 0.9f : 0.8f), 1.0f);

  rt->PushAxisAlignedClip(panel, D2D1_ANTIALIAS_MODE_ALIASED);

  // One clock drives the rows and the bead strip. While a bead is in hand and has left its slot
  // the strip is previewing another screen, so the switch animation stands down.
  const SwitchFrame sw =
      (beadDragFrom_ >= 0 && beadDragTo_ != page_) ? SwitchFrame{} : PageSwitch();

  // The empty message and the rows are each drawn through a lambda, so the switch can paint the
  // outgoing screen (from the snapshot GoToPage kept) and the incoming one with the same code.
  auto paintEmpty = [&]() {
    IDWriteTextFormat* title = Gfx::Format(14.0f * s, 600, 1);
    IDWriteTextFormat* hint = Gfx::Format(12.0f * s, 400, 1);
    // The message sits in the band above the 2x2 command card, never on top of its four buttons.
    const RECT card = ActionsCardRect(metrics);
    const float blockHeight = 44.0f * s;
    float top = static_cast<float>(metrics.listTop);
    float bottom = static_cast<float>(card.top) - 4.0f * s;
    if (bottom - top < blockHeight) {   // no room above the card: use the list band instead
      top = static_cast<float>(metrics.listTop);
      bottom = static_cast<float>(metrics.listBottom);
    }
    float mid = (top + bottom) / 2.0f;
    // Never let the block leave the panel, however small the shutter is.
    mid = std::clamp(mid, panel.top + blockHeight / 2.0f + 4.0f * s,
                     panel.bottom - blockHeight / 2.0f - 4.0f * s);
    DrawLabel(rt, L"No applications yet", title,
              D2D1::RectF(panel.left + 16, mid - 22.0f * s, panel.right - 16, mid - 2.0f * s),
              SetAlpha(Rgba(palette.text, 1.0f), 0.92f));
    DrawLabel(rt, L"Drop an .exe, .lnk, .url or a folder here", hint,
              D2D1::RectF(panel.left + 16, mid + 2.0f * s, panel.right - 16, mid + 22.0f * s),
              SetAlpha(Rgba(palette.textMuted, 1.0f), 0.9f));
  };
  // `live` rows carry the pointer and drag effects; the outgoing snapshot is drawn plain.
  auto paintList = [&](const std::vector<LauncherItem>& list, int scroll, bool live) {
    // Rows are clipped to the page area and offset by the scroll: a screen holds its own items and
    // slides inside itself when they do not all fit.
    rt->PushAxisAlignedClip(
        D2D1::RectF(static_cast<float>(metrics.panelLeft), static_cast<float>(metrics.rowsTop),
                    static_cast<float>(metrics.panelRight),
                    static_cast<float>(metrics.rowsBottom)),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const int rowCount = static_cast<int>(list.size());
    const float rowH = static_cast<float>(std::max(1, metrics.rowHeight));
    const int first =
        std::clamp(scroll / std::max(1, metrics.rowHeight), 0, std::max(0, rowCount - 1));
    const int last = std::min(rowCount, first + metrics.rowsPerPage + 2);
    // How far the row has been moved, measured in rows and kept inside the screen: the pointer drag
    // plus the rows the wheel walked it.
    const bool heldDrag = live && dragPending_ && dragMoved_ && dragFrom_ >= 0;
    const float progress = heldDrag ? DragProgressRows() : 0.0f;
    const int draggedIndex = heldDrag ? dragFrom_ : -1;
    // Proof the wheel really moves the row on screen, not just the drop target: log where the row
    // in hand is painted, once per visible step. The held row is drawn by pixel position, so its
    // index window must not gate it - that is what made the row vanish once the wheel scrolled.
    if (logger_ != nullptr && draggedIndex >= 0) {
      const int key = dragTo_ * 1000 + static_cast<int>(std::lround(progress * 10.0f));
      if (key != dragPaintLogKey_) {
        dragPaintLogKey_ = key;
        const int heldTop = metrics.rowsTop + draggedIndex * metrics.rowHeight - scroll +
                            static_cast<int>(std::lround(progress * rowH));
        const bool onScreen = heldTop + metrics.rowHeight >= metrics.rowsTop &&
                              heldTop <= metrics.rowsBottom;
        logger_(L"Shutter: hold row " + std::to_wstring(dragFrom_) + L" drawn " +
                std::to_wstring(static_cast<int>(std::lround(progress * rowH))) +
                L" px off its slot, drop slot " + std::to_wstring(dragTo_) + L", top " +
                std::to_wstring(heldTop) + L" (view " + std::to_wstring(metrics.rowsTop) + L".." +
                std::to_wstring(metrics.rowsBottom) + L"), on screen " +
                (onScreen ? L"yes" : L"no") + L", index window " + std::to_wstring(first) + L".." +
                std::to_wstring(last) + L", scroll " + std::to_wstring(scroll) + L", rowH " +
                std::to_wstring(metrics.rowHeight) + L".");
      }
    }
    auto paintRow = [&](int index) {
      if (index < 0 || index >= rowCount) return;
      int rowTop = metrics.rowsTop + index * metrics.rowHeight - scroll;
      if (heldDrag) {
        if (index == dragFrom_) {
          // The row in hand tracks the pointer, so it always sits under it.
          rowTop += static_cast<int>(progress * rowH);
        } else {
          // Rows between the old and new position step aside as the pointer passes them: row k
          // starts moving only once the drag has covered k-1 rows, so the list cascades.
          const float distance = static_cast<float>(std::abs(index - dragFrom_));
          const float travelled = std::abs(progress);
          const float eased = std::clamp(travelled - distance + 1.0f, 0.0f, 1.0f);
          const int direction = progress > 0 ? 1 : -1;
          const bool towardsEnd = (index - dragFrom_) * direction > 0;
          if (towardsEnd && eased > 0.0f) {
            rowTop -= direction * static_cast<int>(eased * rowH);
          }
        }
      }
      if (rowTop + metrics.rowHeight < metrics.rowsTop || rowTop > metrics.rowsBottom) return;
      const bool active = live && (index == draggedIndex || index == hoverIndex_ ||
                                   (index == selectedIndex_ && hoverIndex_ < 0));
      PaintRow(metrics, list[static_cast<size_t>(index)], live ? index : -1, rowTop, active);
    };
    // Everything else first, the row in hand last: it must never be covered by the rows it passes.
    for (int i = first; i < last; ++i) {
      if (i != draggedIndex) paintRow(i);
    }
    // The held row is placed by pixels, not by index: the wheel can carry it past the top of the
    // index window while it is still on screen, and gating it by `first..last` made it disappear
    // mid-drag. `paintRow` already drops anything outside the viewport bounds.
    if (draggedIndex >= 0) paintRow(draggedIndex);
    rt->PopAxisAlignedClip();
  };

  if (!sw.on) {
    if (items_.empty()) {
      paintEmpty();
    } else {
      paintList(items_, scroll_, true);
    }
  } else {
    // Both screens are on stage for the length of the switch: the one being left slides out under
    // a fade, the new one glides in from the side its bead sits on, and the rows band clips both
    // so each leaves behind the shutter's edge like a page.
    rt->PushAxisAlignedClip(
        D2D1::RectF(static_cast<float>(metrics.panelLeft), static_cast<float>(metrics.rowsTop),
                    static_cast<float>(metrics.panelRight),
                    static_cast<float>(metrics.rowsBottom)),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float dir = static_cast<float>(sw.dir);
    const float outDx = -dir * sw.travel * sw.eased;
    const float inDx = dir * sw.travel * (1.0f - sw.eased);
    // A layer's mask transform only moves its mask (there is none here), never what is drawn into
    // it: the slide comes from the render target's own transform, set before painting.
    if (sw.alphaOut > 0.004f) {
      rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
                                          D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                          D2D1::IdentityMatrix(), sw.alphaOut),
                    nullptr);
      rt->SetTransform(D2D1::Matrix3x2F::Translation(outDx, 0.0f));
      if (pageSlideOld_.empty()) {
        paintEmpty();
      } else {
        paintList(pageSlideOld_, pageSlideOldScroll_, false);
      }
      rt->SetTransform(D2D1::Matrix3x2F::Identity());
      rt->PopLayer();
    }
    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                        D2D1::IdentityMatrix(), sw.alphaIn),
                  nullptr);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(inDx, 0.0f));
    if (items_.empty()) {
      paintEmpty();
    } else {
      paintList(items_, scroll_, true);
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    rt->PopLayer();
    rt->PopAxisAlignedClip();
  }

  // The page indicator sits above the panel, inside the same window: the panel clip has to come
  // off first, or the rounded shutter would cut the strip away and it would never be seen.
  rt->PopAxisAlignedClip();
  if (metrics.pagerVisible) {
    const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight, metrics.pagerBottom};
    const bool beadHot = pagerHover_ || beadDragFrom_ >= 0;
    const int beadHotIndex = beadDragFrom_ >= 0 ? beadDragTo_ : pagerHoverIndex_;
    // While a bead is in hand the lit slot is the one it would land on, so the indicator shows the
    // destination as it travels.
    const int beadActive = beadDragFrom_ >= 0 ? std::clamp(beadDragTo_, 0, metrics.pageCount - 1)
                                              : metrics.page;
    // The lit bead glides from the old screen's slot to the new one on the same clock as the rows.
    PagerMotion motion{};
    const PagerMotion* moving = nullptr;
    if (sw.on && beadDragFrom_ < 0 && pageSlideFrom_ != pageSlideTo_) {
      motion.from = pageSlideFrom_;
      motion.to = pageSlideTo_;
      motion.t = sw.eased;
      motion.arc = sw.arc;
      moving = &motion;
    }
    DrawPager(rt, area, metrics.pageCount, beadActive, settings_.pagerStyle, metrics.scale,
              Theme::Instance().Dark(), beadHot, beadHotIndex, settings_.pagerColour, moving);
  }
  rt->PushAxisAlignedClip(panel, D2D1_ANTIALIAS_MODE_ALIASED);

  if (dragging_) {
    StrokeRoundRect(rt, panel, radius, SetAlpha(Rgba(Theme::Instance().Accent(), 1.0f), 0.95f),
                    2.0f);
    const std::wstring hint = L"Drop to add";
    IDWriteTextFormat* format = Gfx::Format(12.0f * s, 600, 1);
    const D2D1_SIZE_F size = MeasureLabel(rt, hint, format);
    const D2D1_RECT_F chip = D2D1::RectF(panel.left + (panel.right - panel.left) / 2.0f - 52.0f * s,
                                         panel.top + 6.0f * s,
                                         panel.left + (panel.right - panel.left) / 2.0f + 52.0f * s,
                                         panel.top + 6.0f * s + 22.0f * s);
    FillRoundRect(rt, chip, 11.0f * s, SetAlpha(Rgba(Theme::Instance().Accent(), 1.0f), 0.95f));
    DrawLabel(rt, hint, format, chip, SetAlpha(ColorF{1, 1, 1, 1}, 1.0f));
    (void)size;
  }

  {
    // An icon rail: four glyphs, evenly spread, no boxes and no labels until the pointer arrives.
    // The name appears in a small tooltip above the hovered cell, so the rail stays quiet.
    RECT cells[4];
    ActionButtons(metrics, cells);
    const float iconSide = static_cast<float>(std::clamp(settings_.launcherItemIconSize / 2, 14, 24)) * s;
    IDWriteTextFormat* glyph = Gfx::FormatFamily(L"Segoe Fluent Icons", iconSide, 400, 1);
    if (glyph == nullptr) glyph = Gfx::FormatFamily(L"Segoe MDL2 Assets", iconSide, 400, 1);
    int hoveredCell = -1;   // kept for the highlight only; the rail shows no names
    for (int cell = 0; cell < kActionCount; ++cell) {
      const int command = actionOrder_[cell];
      const D2D1_RECT_F box = D2D1::RectF(static_cast<float>(cells[cell].left),
                                          static_cast<float>(cells[cell].top),
                                          static_cast<float>(cells[cell].right),
                                          static_cast<float>(cells[cell].bottom));
      const bool hovered = command == actionHover_ || (addSheetOpen_ && command == 0);
      if (hovered) {
        hoveredCell = cell;
        const float side = std::min(box.right - box.left, box.bottom - box.top) - 6.0f * s;
        const D2D1_RECT_F chip = D2D1::RectF((box.left + box.right - side) / 2.0f,
                                             (box.top + box.bottom - side) / 2.0f,
                                             (box.left + box.right + side) / 2.0f,
                                             (box.top + box.bottom + side) / 2.0f);
        FillRoundRect(rt, chip, 9.0f * s, Rgba(Theme::Instance().Accent(), 0.18f));
      }
      // The refresh command answers with one turn of its own glyph: a cache drop that finishes in
      // milliseconds is otherwise indistinguishable from a dead button.
      bool spinning = false;
      if (command == 1 && refreshSpinStart_ != 0) {
        const ULONGLONG elapsed = GetTickCount64() - refreshSpinStart_;
        if (elapsed < kRefreshSpinMs) {
          const float t = static_cast<float>(elapsed) / static_cast<float>(kRefreshSpinMs);
          const float eased = t * t * (3.0f - 2.0f * t);
          rt->SetTransform(D2D1::Matrix3x2F::Rotation(
              360.0f * eased, D2D1::Point2F((box.left + box.right) / 2.0f,
                                           (box.top + box.bottom) / 2.0f)));
          spinning = true;
        }
      }
      if (glyph != nullptr) {
        DrawLabel(rt, kActions[command].glyph, glyph, box,
                  hovered ? Rgba(palette.text, 1.0f) : Rgba(palette.textMuted, 0.92f));
      }
      if (spinning) rt->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    // The add sheet sits on top of everything in the panel: it covers the rows it was opened over.
    if (addSheetOpen_) PaintAddSheet(rt, metrics);
  }

  rt->PopAxisAlignedClip();

  // Scroll indicator: a glass channel with a frosted thumb, in the same material as the rest of the
  // shutter instead of a flat grey strip. It is clipped to the panel's rounded shape, so the bar can
  // never show outside the corner, however it bends.
  if (metrics.scrollMax > 0) {
    bool clippedToCorner = false;
    ComPtr<ID2D1RoundedRectangleGeometry> panelShape;
    if (SUCCEEDED(Gfx::D2D()->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(panel, radius, radius), &panelShape))) {
      rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), panelShape.Get()), nullptr);
      clippedToCorner = true;
    }
    const float cornerRadius = static_cast<float>(std::clamp(settings_.cornerRadius, 6, 28)) * s;
    // Thin, and parked in the gutter right of the rows (they stop 6 px inside the panel), so it
    // never sits on an item or on its hover glow.
    // Narrower, and pushed out towards the edge: the rows (and their hover glow) stop 6 px inside
    // the panel, so this leaves a clear gap between the glow and the bar.
    const float laneWidth =
        static_cast<float>(std::clamp(settings_.scrollbarWidth, 2, 8)) * s;
    const float laneRight = panel.right - 0.5f * s;
    const float laneLeft = laneRight - laneWidth;
    const float halfLane = laneWidth / 2.0f;
    // Distance from the panel edge to the centre of the bar. The rail keeps this distance at every
    // point - along the side and around the corners - which is what makes it parallel to the frame.
    const float edgeGap = (panel.right - laneRight) + halfLane;
    const float barGlow = static_cast<float>(std::clamp(settings_.scrollbarGlow, 0, 100)) / 100.0f;
    // The bar now runs the whole rail: from the point where the parallel arc begins at the top
    // corner to its mirror at the bottom, instead of stopping short by the halo's reach. The halo
    // is clipped to the panel shape, so it still cannot escape the rounded corners, and the bar
    // itself keeps the same length whatever the glow setting is.
    const float capInset = 0.5f * s;
    const float trackTop = panel.top + edgeGap + capInset;
    const float trackBottom = panel.bottom - edgeGap - capInset;

    const float visibleFraction = static_cast<float>(panelHeight_) /
                                  static_cast<float>(std::max(1, metrics.contentHeight));
    const float thumbHeight = std::max(28.0f * s, (trackBottom - trackTop) * visibleFraction);
    const float travel = (trackBottom - trackTop) - thumbHeight;
    const float position =
        metrics.scrollMax > 0
            ? travel * (static_cast<float>(scroll_) / static_cast<float>(metrics.scrollMax))
            : 0.0f;
    const D2D1_RECT_F thumb =
        D2D1::RectF(laneLeft, trackTop + position, laneRight, trackTop + position + thumbHeight);
    // Colour comes from the settings: neutral by default, the accent on demand, or any colour.
    unsigned thumbInk = palette.dark ? 0xFFFFFF : 0x000000;
    if (settings_.scrollbarColorMode == L"Accent") {
      thumbInk = Theme::Instance().Accent();
    } else if (settings_.scrollbarColorMode == L"Custom") {
      thumbInk = settings_.scrollbarColor & 0xFFFFFFu;
    }
    const float thumbAlpha =
        static_cast<float>(std::clamp(settings_.scrollbarOpacity, 5, 100)) / 100.0f;
    const float halfWidth = laneWidth / 2.0f;
    // The lane runs parallel to the shutter's edge: along the straight side it keeps its distance,
    // and around each corner it follows an arc of the same radius, inset by exactly that distance.
    // The bar therefore curves with the frame instead of being cut by it.
    auto laneCentre = [&](float y) {
      const float straight = laneLeft + halfLane;
      const float radius = cornerRadius - edgeGap;      // radius of the parallel arc
      if (radius <= 0.5f) return straight;
      const float centreX = panel.right - cornerRadius;
      if (y < panel.top + cornerRadius) {
        const float dy = (panel.top + cornerRadius) - y;
        if (dy <= radius) {
          return centreX + std::sqrt(std::max(0.0f, radius * radius - dy * dy));
        }
      } else if (y > panel.bottom - cornerRadius) {
        const float dy = y - (panel.bottom - cornerRadius);
        if (dy <= radius) {
          return centreX + std::sqrt(std::max(0.0f, radius * radius - dy * dy));
        }
      }
      return straight;
    };

    ComPtr<ID2D1PathGeometry> line;
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(Gfx::D2D()->CreatePathGeometry(&line)) && SUCCEEDED(line->Open(&sink))) {
      // A fine step (half a pixel) keeps the curve smooth: a coarse polyline is what looked jagged
      // once the stroke is only 2.5 px wide.
      const float step = std::max(0.5f * s, 0.35f);
      sink->BeginFigure(D2D1::Point2F(laneCentre(thumb.top), thumb.top), D2D1_FIGURE_BEGIN_HOLLOW);
      for (float y = thumb.top; y < thumb.bottom; y += step) {
        sink->AddLine(D2D1::Point2F(laneCentre(y), y));
      }
      sink->AddLine(D2D1::Point2F(laneCentre(thumb.bottom), thumb.bottom));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();

      D2D1_STROKE_STYLE_PROPERTIES props{};
      props.startCap = D2D1_CAP_STYLE_ROUND;
      props.endCap = D2D1_CAP_STYLE_ROUND;
      props.dashCap = D2D1_CAP_STYLE_ROUND;
      props.lineJoin = D2D1_LINE_JOIN_ROUND;
      ComPtr<ID2D1StrokeStyle> style;
      // Neutral ink, not the accent: on a tinted glass panel an accent bar reads as a second accent
      // and competes with the row highlight.
      const D2D1_COLOR_F color =
          D2D1::ColorF(static_cast<float>((thumbInk >> 16) & 0xFF) / 255.0f,
                       static_cast<float>((thumbInk >> 8) & 0xFF) / 255.0f,
                       static_cast<float>(thumbInk & 0xFF) / 255.0f, thumbAlpha);
      ComPtr<ID2D1SolidColorBrush> brush;
      if (SUCCEEDED(Gfx::D2D()->CreateStrokeStyle(props, nullptr, 0, &style)) &&
          SUCCEEDED(rt->CreateSolidColorBrush(color, &brush))) {
        // Plain and solid: one stroke with round caps. The halo is optional and comes from the
        // settings, so the bar can be quiet or lit up without touching the code.
        const D2D1_ANTIALIAS_MODE previous = rt->GetAntialiasMode();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const float glow = barGlow;
        if (glow > 0.01f) {
          // The halo may grow outward, but never so far that it reaches the rows' hover glow:
          // the clear channel between them is what keeps the two from melting together.
          const float halfHalo = laneWidth * (1.0f + 2.5f * glow) / 2.0f;
          const float laneCentreX = laneLeft + laneWidth / 2.0f;
          const float clearToRows = laneCentreX - static_cast<float>(metrics.contentRight) -
                                    Scale(2, dpi_);
          const float allowed = std::max(laneWidth / 2.0f, clearToRows);
          const float haloWidth = std::min(laneWidth * (1.0f + 2.5f * glow), allowed * 2.0f);
          ComPtr<ID2D1SolidColorBrush> halo;
          if (haloWidth > laneWidth * 1.05f &&
              SUCCEEDED(rt->CreateSolidColorBrush(
                  D2D1::ColorF(color.r, color.g, color.b, 0.28f * glow), &halo))) {
            rt->DrawGeometry(line.Get(), halo.Get(), haloWidth, style.Get());
          }
        }
        rt->DrawGeometry(line.Get(), brush.Get(), laneWidth, style.Get());
        rt->SetAntialiasMode(previous);
      }
    } else {
      FillRoundRect(rt, thumb, laneWidth / 2.0f, Rgba(thumbInk, thumbAlpha));
    }
    if (clippedToCorner) rt->PopLayer();
  }
}

void LauncherWindow::PaintRow(const Metrics& metrics, const LauncherItem& item, int index, int top,
                              bool highlighted) {
  ID2D1RenderTarget* rt = surface_.Target();
  const ThemePalette& palette = Theme::Instance().Palette();
  const float s = metrics.scale;
  // index -1 is a row of the screen being left: it is drawn plain, with none of the live state
  // (armed minus, drag line) that belongs to the screen the pointer is actually on.
  const bool live = index >= 0;
  const bool armed = live && armedIndex_ == index;

  const D2D1_RECT_F row = D2D1::RectF(
      static_cast<float>(metrics.panelLeft + Scale(6, dpi_)), static_cast<float>(top),
      static_cast<float>(metrics.contentRight),
      static_cast<float>(top + metrics.rowHeight));

  // While a row is being dragged, the one picked up fades and a line marks where it would land.
  const bool dragging = dragPending_ && dragMoved_ && dragFrom_ >= 0 && dragTo_ >= 0 &&
                        dragTo_ != dragFrom_;
  const bool draggedRow = live && dragging && index == dragFrom_;
  if (live && dragging && index == dragTo_) {
    const bool below = dragTo_ > dragFrom_;
    const float y = below ? row.bottom - 1.0f * s : row.top;
    ComPtr<ID2D1SolidColorBrush> brush;
    const ColorF accent = Rgba(Theme::Instance().Accent(), 1.0f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(
            D2D1::ColorF(accent.r, accent.g, accent.b, accent.a), &brush))) {
      rt->FillRectangle(D2D1::RectF(row.left + 4.0f * s, y - 1.0f * s, row.right - 4.0f * s,
                                    y + 1.0f * s),
                        brush.Get());
    }
  }

  // Concentric with the panel: the row sits 6 logical pixels inside it, so its radius is the panel
  // radius minus that inset. A hover highlight with its own idea of roundness is what made the
  // accent halo look out of step with the Corner radius setting.
  const float inset = 6.0f * s;
  const float panelRadius = static_cast<float>(settings_.cornerRadius) * s;
  // A row can never be rounder than half its own height, however large the corner radius is.
  const float rowHalf = (row.bottom - row.top) / 2.0f;
  const float rowRadius = std::min(std::max(2.0f * s, panelRadius - inset), rowHalf);
  if (highlighted) {
    const ColorF hoverFill = MixColors(Rgba(palette.hover, 1.0f),
                                      Rgba(Theme::Instance().Accent(), 1.0f), 0.28f);
    FillRoundRect(rt, row, rowRadius, SetAlpha(hoverFill, palette.dark ? 0.75f : 0.9f));
  }
  if (armed) {
    // The armed row speaks the shutter's glass language: a faint accent wash and a glass rim, so it
    // is clear which row the minus belongs to.
    const ColorF accent = Rgba(Theme::Instance().Accent(), 1.0f);
    const ColorF wash = MixColors(Rgba(palette.hover, 1.0f), accent, 0.30f);
    FillRoundRect(rt, row, rowRadius, SetAlpha(wash, palette.dark ? 0.55f : 0.65f));
    StrokeRoundRect(rt, row, rowRadius, SetAlpha(accent, 0.50f), 1.2f * s);
  }

  const int iconSize = metrics.iconSize;
  const float iconLeft = row.left + 10.0f * s;
  const float iconTop = (row.top + row.bottom) / 2.0f - static_cast<float>(iconSize) / 2.0f;

  if (ID2D1Bitmap* bitmap = IconFor(item, iconSize)) {
    rt->DrawBitmap(bitmap, D2D1::RectF(iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize),
                   1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
  } else {
    const D2D1_ROUNDED_RECT placeholder =
        D2D1::RoundedRect(D2D1::RectF(iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize),
                          3.0f * s, 3.0f * s);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(rt->CreateSolidColorBrush(
            D2D1::ColorF(static_cast<float>((palette.textMuted >> 16) & 0xFF) / 255.0f,
                         static_cast<float>((palette.textMuted >> 8) & 0xFF) / 255.0f,
                         static_cast<float>(palette.textMuted & 0xFF) / 255.0f, 0.22f),
            &brush))) {
      rt->FillRoundedRectangle(placeholder, brush.Get());
    }
  }

  const float textLeft = iconLeft + static_cast<float>(iconSize) + 12.0f * s;
  float textRight = row.right - 12.0f * s;
  if (armed) {
    // Leave room for the minus: the name is cut short rather than running under the button.
    const RECT minus = RemoveButtonRect(metrics, index);
    textRight = std::min(textRight, static_cast<float>(minus.left) - 8.0f * s);
  }
  // Medium, not Regular: MiSans' UI weight is what makes the list read crisply at this size.
  const wchar_t* itemFamily =
      settings_.launcherItemFontFamily.empty() ? nullptr : settings_.launcherItemFontFamily.c_str();
  IDWriteTextFormat* format = Gfx::FormatFamily(
      itemFamily, static_cast<float>(std::clamp(settings_.launcherItemFontSize, 11, 26)) * s, 500, 0);
  DrawLabel(rt, item.name, format,
            D2D1::RectF(textLeft, row.top, std::max(textLeft + 8.0f, textRight), row.bottom),
            SetAlpha(Rgba(palette.text, 1.0f), item.broken ? 0.55f : 0.97f));

  if (item.broken) {
    // The name carries the mark itself: a hairline through the word instead of a "missing" tag, so
    // the row keeps its rhythm and the warning stays quiet. The line stops where the label does.
    const float nameWidth = std::min(Gfx::MeasureTextWidth(item.name, format), textRight - textLeft);
    if (nameWidth > 2.0f * s) {
      ComPtr<ID2D1SolidColorBrush> brush;
      const ColorF ink = SetAlpha(Rgba(palette.danger, 1.0f), 0.85f);
      if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(ink.r, ink.g, ink.b, ink.a), &brush))) {
        const float lineY = (row.top + row.bottom) / 2.0f;
        rt->DrawLine(D2D1::Point2F(textLeft, lineY),
                     D2D1::Point2F(textLeft + nameWidth, lineY), brush.Get(), 1.1f * s);
      }
    }
  }

  if (armed) {
    // Style H: a bare line trash glyph on the row's right end - no plate, no rim, no glass. It sits
    // muted like the rest of the row chrome and, under the pointer or while held, turns the danger
    // red with a soft red halo; that is the only feedback it needs.
    const RECT mb = RemoveButtonRect(metrics, static_cast<int>(index));
    const float midX = (static_cast<float>(mb.left) + static_cast<float>(mb.right)) / 2.0f;
    const float midY = (static_cast<float>(mb.top) + static_cast<float>(mb.bottom)) / 2.0f;
    const float glyph = 19.0f * s;
    const bool hot = minusHover_ || minusPressedIndex_ == static_cast<int>(index);
    const D2D1_RECT_F glyphBox = D2D1::RectF(midX - glyph / 2.0f, midY - glyph / 2.0f,
                                             midX + glyph / 2.0f, midY + glyph / 2.0f);
    if (hot) {
      // Hover: no halo. A small downward arrow above the middle of the can says "into the bin";
      // it uses the row's ink colour, so it is white on the dark shutter and dark on the light one.
      const ColorF ink = Rgba(palette.text, 0.97f);
      const float visibleTop = glyphBox.top + glyph * (4.0f / 24.0f);   // the lid sits at 4/24
      // A little more air above the lid, a smaller head and a longer tail than the first pass.
      const float tipY = visibleTop - 3.0f * s;
      const float headSide = 16.0f * s;
      const float headTop = tipY - headSide * (15.6f / 24.0f);
      const float stemTop = tipY - 10.0f * s;
      const float stemBottom = tipY - 3.2f * s;
      FillRoundRect(rt, D2D1::RectF(midX - 0.9f * s, stemTop, midX + 0.9f * s, stemBottom),
                    0.9f * s, ink);
      DrawGlyph(rt, Glyph::ChevronDown,
                D2D1::RectF(midX - headSide / 2.0f, headTop, midX + headSide / 2.0f,
                            headTop + headSide),
                ink, 1.9f * s);
    }
    DrawGlyph(rt, Glyph::Trash, glyphBox, Rgba(hot ? palette.danger : palette.textMuted, 1.0f),
              1.75f * s);
  }
}

ID2D1Bitmap* LauncherWindow::IconFor(const LauncherItem& item, int sizePx) {
  if (icons_ == nullptr || item.iconPath.empty()) return nullptr;
  // Always extract at least this large and let the draw scale it: a shell icon extraction costs
  // tens of milliseconds, and dragging the icon-size stepper must not pay for it on every step.
  const int extractPx = std::max(sizePx, Scale(32, dpi_));
  const std::wstring key = ToLower(item.iconPath) + L"#" + std::to_wstring(item.iconIndex) + L"#" +
                           std::to_wstring(extractPx);
  const auto found = iconBitmaps_.find(key);
  if (found != iconBitmaps_.end()) return found->second.Get();

  const IconPixels* pixels = icons_->Get(item.iconPath, item.iconIndex, extractPx);
  ComPtr<ID2D1Bitmap> bitmap;
  if (pixels != nullptr) bitmap = BitmapFromPixels(surface_.Target(), *pixels);
  iconBitmaps_.emplace(key, bitmap);
  return bitmap.Get();
}

int LauncherWindow::PageCount() const { return ComputeMetrics().pageCount; }

bool LauncherWindow::DebugClickPage(int page) {
  const Metrics metrics = ComputeMetrics();
  if (!metrics.pagerVisible || page < 0 || page >= metrics.pageCount) return false;
  const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight, metrics.pagerBottom};
  const std::vector<RECT> slots =
      PagerSlots(area, metrics.pageCount, settings_.pagerStyle, metrics.page, metrics.scale, true);
  if (page >= static_cast<int>(slots.size())) return false;
  const RECT& slot = slots[static_cast<size_t>(page)];
  const LPARAM point = MAKELPARAM((slot.left + slot.right) / 2, (slot.top + slot.bottom) / 2);
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, point);
  if (logger_) {
    logger_(L"Pager: click on slot " + std::to_wstring(page + 1) + L" of " +
            std::to_wstring(metrics.pageCount) + L", now page " + std::to_wstring(page_ + 1) +
            L", style '" + settings_.pagerStyle + L"', visible " +
            (metrics.pagerVisible ? L"yes" : L"no") + L", area " +
            std::to_wstring(metrics.pagerLeft) + L"," + std::to_wstring(metrics.pagerTop) + L"," +
            std::to_wstring(metrics.pagerRight) + L"," + std::to_wstring(metrics.pagerBottom));
  }
  return page_ == page;
}

bool LauncherWindow::DebugPageGoto(int page, int holdMs) {
  const bool moved = GoToPage(page - 1);
  if (!moved) return false;
  if (holdMs >= 0) {
    // Freeze the switch so a screenshot lands mid-flight instead of after it settled.
    pageSlideHoldMs_ = holdMs;
    Repaint();
  }
  if (logger_) {
    logger_(L"Screens: test switch to " + std::to_wstring(page_) + L" held at " +
            std::to_wstring(holdMs) + L" ms of " + std::to_wstring(PageSlideMs()) +
            L", rows " + std::to_wstring(items_.size()) + L", outgoing " +
            std::to_wstring(pageSlideOld_.size()) + L", dir " + std::to_wstring(pageSlideDir_) +
            L".");
  }
  return true;
}

std::wstring LauncherWindow::DebugPagerPlacement() const {
  const Metrics m = const_cast<LauncherWindow*>(this)->ComputeMetrics();
  std::wstringstream out;
  out << (pagerAtBottom_ ? L"below" : L"above") << L": panel y " << m.panelTop << L".."
      << m.panelBottom << L", strip y " << m.pagerTop << L".." << m.pagerBottom << L", band y "
      << m.pagerBand.top << L".." << m.pagerBand.bottom << L", count " << m.pageCount;
  return out.str();
}

bool LauncherWindow::DebugPageGrow(int targetPage) {
  const Metrics before = ComputeMetrics();
  if (!before.pagerVisible) return false;
  const RECT area{before.pagerLeft, before.pagerTop, before.pagerRight, before.pagerBottom};
  const std::vector<RECT> slots =
      PagerSlots(area, before.pageCount, settings_.pagerStyle, before.page, before.scale, true);
  if (targetPage < 0 || targetPage >= static_cast<int>(slots.size())) return false;
  POINT screen{(slots[static_cast<size_t>(targetPage)].left +
                slots[static_cast<size_t>(targetPage)].right) / 2,
               (slots[static_cast<size_t>(targetPage)].top +
                slots[static_cast<size_t>(targetPage)].bottom) / 2};
  ClientToScreen(hwnd_, &screen);
  const int rowsBefore = static_cast<int>(items_.size());
  const bool switched = HandlePagerPress(screen);
  // Same physical press, delivered after the panel resized: its client coordinates are new.
  POINT again = screen;
  ScreenToClient(hwnd_, &again);
  const int dragBefore = dragFrom_;
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(again.x, again.y));
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(again.x, again.y));
  if (logger_) {
    logger_(L"Pager: grow probe - pressed bead " + std::to_wstring(targetPage + 1) + L" at screen " +
            std::to_wstring(screen.x) + L"," + std::to_wstring(screen.y) + L", re-delivered at " +
            std::to_wstring(again.x) + L"," + std::to_wstring(again.y) + L", switched=" +
            std::to_wstring(switched ? 1 : 0) + L", rows " + std::to_wstring(rowsBefore) + L" -> " +
            std::to_wstring(items_.size()) + L", row pressed=" +
            std::to_wstring(dragFrom_ != dragBefore ? 1 : 0) + L", page " +
            std::to_wstring(page_ + 1) + L".");
  }
  return switched;
}

bool LauncherWindow::HandlePagerPress(POINT screen) {
  if (hwnd_ == nullptr || !IsVisible()) return false;
  POINT pt = screen;
  ScreenToClient(hwnd_, &pt);
  const Metrics metrics = ComputeMetrics();
  if (!metrics.pagerVisible) return false;
  const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight, metrics.pagerBottom};
  const RECT& band = metrics.pagerBand;
  if (!PtInRect(&band, pt)) return false;
  const int hit = PagerHitTest(area, metrics.pageCount, settings_.pagerStyle, metrics.page, pt,
                               metrics.scale, true);
  if (hit < 0) return false;
  if (logger_) {
    logger_(L"Pager: press at " + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) +
            L" (screen " + std::to_wstring(screen.x) + L"," + std::to_wstring(screen.y) +
            L", tab " + std::to_wstring(metrics.panelTop) + L", band " +
            std::to_wstring(band.top) + L".." + std::to_wstring(band.bottom) + L", strip " +
            std::to_wstring(area.top) + L".." + std::to_wstring(area.bottom) + L") switches " +
            std::to_wstring(metrics.page + 1) + L" -> " + std::to_wstring(hit + 1) + L" of " +
            std::to_wstring(metrics.pageCount));
  }
  swallowPressUntil_ = GetTickCount64() + 350;
  GoToPage(hit);
  // The press already picked the screen up: moving the pointer sideways now drags its bead.
  ArmBeadDrag(hit, pt.x);
  return true;
}

bool LauncherWindow::DebugBeadDrag(int from, int to) {
  const Metrics metrics = ComputeMetrics();
  if (!metrics.pagerVisible || from < 0 || from >= metrics.pageCount || to < 0 ||
      to >= metrics.pageCount) {
    return false;
  }
  const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight, metrics.pagerBottom};
  const std::vector<RECT> slots =
      PagerSlots(area, metrics.pageCount, settings_.pagerStyle, metrics.page, metrics.scale, true);
  if (from >= static_cast<int>(slots.size()) || to >= static_cast<int>(slots.size())) return false;
  const RECT& a = slots[static_cast<size_t>(from)];
  const RECT& b = slots[static_cast<size_t>(to)];
  const int y = (a.top + a.bottom) / 2;
  const int x0 = (a.left + a.right) / 2;
  const int x1 = (b.left + b.right) / 2;
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x0, y));
  // Walk the pointer over to the target slot in a few steps, the way a hand would.
  for (int step = 1; step <= 4; ++step) {
    const int x = x0 + (x1 - x0) * step / 4;
    SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y));
  }
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(x1, y));
  if (logger_) {
    logger_(L"Screens: bead drag test " + std::to_wstring(from + 1) + L" -> " +
            std::to_wstring(to + 1) + L", page now " + std::to_wstring(page_ + 1) +
            L" with " + std::to_wstring(items_.size()) + L" row(s), drag state " +
            (beadDragFrom_ < 0 ? L"released" : L"STUCK"));
  }
  // The page never leaves its slot: a drop leaves it holding the screen that slid in.
  return page_ == from && beadDragFrom_ < 0;
}

void LauncherWindow::PulseRefresh() {
  if (hwnd_ == nullptr) return;
  refreshSpinStart_ = GetTickCount64();
  SetTimer(hwnd_, kRefreshSpinTimerId, 15, nullptr);
  Repaint();
}

bool LauncherWindow::DebugPostActionClick(int cell) {
  if (cell < 0 || cell >= 4) return false;
  RECT cells[4];
  ActionButtons(ComputeMetrics(), cells);
  const RECT& r = cells[cell];
  const LPARAM at = MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2);
  // Posted, not sent: the command runs inside its own handler and a native popup there would
  // block SendMessage until the menu closes.
  PostMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, at);
  PostMessageW(hwnd_, WM_LBUTTONUP, 0, at);
  if (logger_) {
    logger_(L"Strip: test click posted on cell " + std::to_wstring(cell) + L" at " +
            std::to_wstring((r.left + r.right) / 2) + L"," +
            std::to_wstring((r.top + r.bottom) / 2));
  }
  return true;
}

bool LauncherWindow::DebugAddSheetPick(int item, bool openFirst) {
  if (item < 0 || item >= kAddSheetRows) return false;
  if (openFirst) {
    // Press the "+" cell so the sheet drops open; sent, not posted, so it is up on return.
    RECT cells[4];
    ActionButtons(ComputeMetrics(), cells);
    for (int cell = 0; cell < 4; ++cell) {
      if (actionOrder_[cell] != 0) continue;
      const LPARAM at = MAKELPARAM((cells[cell].left + cells[cell].right) / 2,
                                   (cells[cell].top + cells[cell].bottom) / 2);
      SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, at);
      SendMessageW(hwnd_, WM_LBUTTONUP, 0, at);
      break;
    }
  }
  if (!addSheetOpen_) return false;
  RECT rows[kAddSheetRows];
  AddSheetRows(ComputeMetrics(), rows);
  const POINT pt{(rows[item].left + rows[item].right) / 2,
                 (rows[item].top + rows[item].bottom) / 2};
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
  if (logger_) {
    logger_(L"Strip: test click posted on add row " + std::to_wstring(item) + L" at " +
            std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y));
  }
  return true;
}

bool LauncherWindow::DebugClickPageOffset(int page, int dx, int dy) {
  const Metrics metrics = ComputeMetrics();
  if (!metrics.pagerVisible || page < 0 || page >= metrics.pageCount) return false;
  const int before = page_;
  const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight, metrics.pagerBottom};
  const std::vector<RECT> slots =
      PagerSlots(area, metrics.pageCount, settings_.pagerStyle, metrics.page, metrics.scale, true);
  if (page >= static_cast<int>(slots.size())) return false;
  const RECT& slot = slots[static_cast<size_t>(page)];
  const POINT pt{(slot.left + slot.right) / 2 + dx, (slot.top + slot.bottom) / 2 + dy};
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
  SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
  if (logger_) {
    logger_(L"Pager: near click at " + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) +
            L" (slot " + std::to_wstring(page + 1) + L"+" + std::to_wstring(dx) + L"," +
            std::to_wstring(dy) + L"), page " + std::to_wstring(before + 1) + L" -> " +
            std::to_wstring(page_ + 1) + L", style '" + settings_.pagerStyle + L"'.");
  }
  return page_ == page;
}

bool LauncherWindow::DebugWheel(int notches) {
  const int before = page_;
  const int scrollBefore = scroll_;
  const int count = std::abs(notches);
  for (int i = 0; i < count; ++i) {
    SendMessageW(hwnd_, WM_MOUSEWHEEL,
                 MAKEWPARAM(0, notches > 0 ? WHEEL_DELTA : -WHEEL_DELTA), 0);
  }
  if (logger_) {
    logger_(L"Wheel: " + std::to_wstring(notches) + L" notch(es), page " +
            std::to_wstring(before + 1) + L" -> " + std::to_wstring(page_ + 1) + L", scroll " +
            std::to_wstring(scrollBefore) + L" -> " + std::to_wstring(scroll_) + L", pages " +
            std::to_wstring(PageCount()) + L", rows " + std::to_wstring(items_.size()) +
            L", scrollMax " + std::to_wstring(ComputeMetrics().scrollMax) + L", pager " +
            (ComputeMetrics().pagerVisible ? L"on" : L"off") + L".");
  }
  return page_ == before;
}

// Test hook: the same press / move / wheel / release sequence a hand would produce, so the wheel
// path is proven end to end instead of by reading the code.
std::wstring LauncherWindow::DebugWheelDrag(int row, int notches, bool release, bool moveFirst) {
  if (hwnd_ == nullptr) return L"wheel drag: no window";
  const Metrics metrics = ComputeMetrics();
  const int count = static_cast<int>(items_.size());
  if (row < 0 || row >= count) return L"wheel drag: row out of range";
  const int x = (metrics.panelLeft + metrics.contentRight) / 2;
  const int y = metrics.rowsTop + row * metrics.rowHeight - scroll_ + metrics.rowHeight / 2;
  if (y < metrics.rowsTop || y > metrics.rowsBottom) {
    return L"wheel drag: row " + std::to_wstring(row) + L" is off screen (rows " +
           std::to_wstring(metrics.rowsTop) + L".." + std::to_wstring(metrics.rowsBottom) +
           L", row height " + std::to_wstring(metrics.rowHeight) + L", scroll " +
           std::to_wstring(scroll_) + L", " + std::to_wstring(count) + L" rows, " +
           std::to_wstring(metrics.rowsPerPage) + L" per page)";
  }
  const std::wstring picked = items_[static_cast<size_t>(row)].name;
  SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
  SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
  // A few pixels of travel lift the row, exactly like a real drag. moveFirst=false keeps the pointer
  // still, which is the gesture that used to slide the row out from under the hand.
  const int dy = moveFirst ? Scale(6, dpi_) : 0;
  if (moveFirst) SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y + dy));
  const int notches_abs = std::abs(notches);
  for (int i = 0; i < notches_abs; ++i) {
    // Same entry point the raw wheel packet uses: one row per notch. A real hand turns the wheel
    // far slower than this, so the pause keeps the test honest about duplicate delivery.
    HandleDragWheel(notches > 0 ? WHEEL_DELTA : -WHEEL_DELTA);
    Sleep(45);
  }
  const bool lifted = dragPending_ && dragMoved_;
  const int target = dragTo_;

  if (release) SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(x, y + dy));
  const auto at = [this](const std::wstring& name) {
    for (size_t i = 0; i < items_.size(); ++i) {
      if (items_[i].name == name) return static_cast<int>(i);
    }
    return -1;
  };
  const int landed = at(picked);
  const int scrollAfterDrop = scroll_;
  std::wstring order;
  for (size_t i = 0; i < items_.size(); ++i) {
    if (!order.empty()) order += L", ";
    order += items_[i].name;
  }
  const std::wstring line =
      L"wheel drag: row " + std::to_wstring(row) + L" '" + picked + L"', lifted " +
      (lifted ? L"yes" : L"no") + L", notches " + std::to_wstring(notches) + L", scroll " +
      std::to_wstring(scroll_) + L", target " + std::to_wstring(target) + L", landed " +
      std::to_wstring(landed) + L", scroll after drop " + std::to_wstring(scrollAfterDrop) +
      L"; order " + order;
  if (logger_) logger_(line);
  return line;
}

// One notch while a row is in the hand: it scrolls the list only. Shared by the raw-input path and
// the window message, so both behave the same.
bool LauncherWindow::HandleDragWheel(int delta) {
  if (delta == 0 || !dragPending_ || dragFrom_ < 0) return false;
  // Raw input and the window message both report the same notch, a millisecond or two apart. The
  // first one to arrive owns it; anything further apart is a real second turn of the wheel.
  const ULONGLONG nowTick = GetTickCount64();
  if (nowTick - lastDragWheelTick_ < 12 && delta == lastDragWheelDelta_) return false;
  lastDragWheelTick_ = nowTick;
  lastDragWheelDelta_ = delta;
  const Metrics metrics = ComputeMetrics();
  // A wheel turn while a row is in the hand scrolls the list and nothing else: the row stays where
  // the hand holds it, the rows travel under it, and the drop slot is whatever ends up beneath the
  // pointer. Swallow the notch either way so the scroll is never applied twice.
  if (metrics.scrollMax > 0 && metrics.rowHeight > 0) {
    const int step = delta > 0 ? -1 : 1;
    scroll_ = std::clamp(scroll_ + step * metrics.rowHeight, 0, metrics.scrollMax);
    ClampScroll();
    const int rowCount = static_cast<int>(items_.size());
    if (rowCount > 0) {
      dragTo_ = std::clamp(dragFrom_ + static_cast<int>(std::lround(DragProgressRows())), 0,
                           rowCount - 1);
    }
    if (logger_) {
      logger_(L"Shutter: wheel while holding row " + std::to_wstring(dragFrom_) +
              L" scrolls - scroll " + std::to_wstring(scroll_) + L" of " +
              std::to_wstring(metrics.scrollMax) + L", drop slot " + std::to_wstring(dragTo_) +
              L", hand at " + std::to_wstring(dragPointerY_) + L".");
    }
    Repaint();
  }
  return true;
}

std::wstring LauncherWindow::DebugPagerReport() const {
  const Metrics metrics = ComputeMetrics();
  return L"Pager: style '" + settings_.pagerStyle + L"', pages " +
         std::to_wstring(metrics.pageCount) + L", page " + std::to_wstring(metrics.page + 1) +
         L", visible " + (metrics.pagerVisible ? L"yes" : L"no") + L", strip " +
         std::to_wstring(metrics.pagerLeft) + L"," + std::to_wstring(metrics.pagerTop) + L"," +
         std::to_wstring(metrics.pagerRight) + L"," + std::to_wstring(metrics.pagerBottom) +
         L", window " + std::to_wstring(panelWidth_) + L"x" + std::to_wstring(panelHeight_) +
         L", rows/page " + std::to_wstring(metrics.rowsPerPage) + L", rowH " +
         std::to_wstring(metrics.rowHeight) + L", scale " + std::to_wstring(metrics.scale);
}

bool LauncherWindow::GoToPage(int page) {
  const Metrics metrics = ComputeMetrics();
  const int target = std::clamp(page, 0, metrics.pageCount - 1);
  if (target == page_) return false;
  pageSlideDir_ = target > page_ ? 1 : -1;
  // Keep the screen being left for the length of the switch: its rows slide off to the side while
  // the new screen's rows glide in behind them, so the click reads as a page turning and not as a
  // list blinking to its next contents. The snapshot is taken before the callback swaps the list.
  pageSlideFrom_ = page_;
  pageSlideTo_ = target;
  pageSlideOld_ = items_;
  pageSlideOldScroll_ = scroll_;
  page_ = target;
  // Nothing carries over from the old screen: no armed minus, no hover, no scroll, no selection.
  scroll_ = 0;
  hoverIndex_ = -1;
  selectedIndex_ = -1;
  pagerHoverIndex_ = -1;
  armedIndex_ = -1;
  minusPressedIndex_ = -1;
  minusHover_ = false;
  // The rows of the new screen come in while the caller hands the list over through SetItems.
  if (animationEnabled_ && hwnd_ != nullptr) {
    pageSlideOn_ = true;
    pageSlideHoldMs_ = -1;
    pageSlideStarted_ = GetTickCount64();
    SetTimer(hwnd_, kPageSlideTimerId, 15, nullptr);
  } else {
    pageSlideOn_ = false;
    pageSlideOld_.clear();
    pageSlideOldScroll_ = 0;
  }
  if (callbacks_.onPageChanged) callbacks_.onPageChanged(page_);
  if (logger_) {
    logger_(L"Pager: screen " + std::to_wstring(page_ + 1) + L" of " +
            std::to_wstring(metrics.pageCount) + L".");
  }
  Repaint();
  return true;
}

void LauncherWindow::ArmBeadDrag(int slot, int x) {
  beadDragFrom_ = slot;
  beadDragTo_ = slot;
  beadDragStartX_ = x;
  beadDragMoved_ = false;
  // The pointer is held for the whole drag: the bead has to keep tracking it even when it leaves
  // the strip or the panel.
  if (GetCapture() != hwnd_) SetCapture(hwnd_);
}

void LauncherWindow::UpdateBeadDrag(int x) {
  if (beadDragFrom_ < 0) return;
  // A few pixels of shake while pressing is still a click on the bead.
  if (!beadDragMoved_ && std::abs(x - beadDragStartX_) < Scale(6, dpi_)) return;
  beadDragMoved_ = true;
  const Metrics metrics = ComputeMetrics();
  if (!metrics.pagerVisible || metrics.pageCount <= 1) {
    beadDragTo_ = 0;
    return;
  }
  const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight, metrics.pagerBottom};
  const std::vector<RECT> slots = PagerSlots(area, metrics.pageCount, settings_.pagerStyle,
                                             std::clamp(beadDragTo_, 0, metrics.pageCount - 1),
                                             metrics.scale, true);
  // The nearest slot by distance to its edges (so a bead pulled just past a neighbour already
  // counts for that neighbour), ties broken by how close the pointer is to its centre.
  const int current = std::clamp(beadDragTo_, 0, metrics.pageCount - 1);
  int nearest = current;
  int best = INT_MAX;
  int here = INT_MAX;
  for (size_t i = 0; i < slots.size(); ++i) {
    const RECT& slot = slots[i];
    const int centre = (slot.left + slot.right) / 2;
    const int edge = x < slot.left ? slot.left - x : (x > slot.right ? x - slot.right : 0);
    const int score = edge * 4 + std::abs(x - centre);
    if (static_cast<int>(i) == current) here = score;
    if (score < best) {
      best = score;
      nearest = static_cast<int>(i);
    }
  }
  nearest = std::clamp(nearest, 0, metrics.pageCount - 1);
  // A dead band around the boundary: the target only moves once the pointer is properly into the
  // next slot. Sitting on the line between two beads flipped the target (and with it the preview
  // and the bead sizes) back and forth, which is what read as the window trembling.
  if (nearest != current && here != INT_MAX) {
    const RECT& cur = slots[static_cast<size_t>(current)];
    const int band = std::max(Scale(6, dpi_), static_cast<int>((cur.right - cur.left) / 4));
    if (here - best < band) nearest = current;
  }
  if (nearest != beadDragTo_) {
    beadDragTo_ = nearest;
    // The shutter follows the bead: the screen that would take this page's place is shown at once,
    // so the swap is visible while it happens rather than after the drop.
    if (onPagePreview) onPagePreview(beadDragFrom_, beadDragTo_);
    Repaint();
  }
}

void LauncherWindow::FinishBeadDrag(bool cancel) {
  if (beadDragFrom_ < 0) return;
  const int from = beadDragFrom_;
  const int to = beadDragTo_;
  const bool moved = beadDragMoved_;
  beadDragFrom_ = -1;
  beadDragTo_ = -1;
  beadDragMoved_ = false;
  if (GetCapture() == hwnd_) ReleaseCapture();
  if (cancel || !moved || to == from) {
    // Nothing moved: put the list back to the screen this page really holds.
    if (moved && onPagePreview) onPagePreview(from, from);
    ResizeToContent();   // the preview ran inside the frozen size; settle it now
    Repaint();
    return;
  }
  // The page stays where it is and now holds the screen that slid into its place, exactly as the
  // preview showed it.
  if (logger_) {
    logger_(L"Screens: bead dragged from slot " + std::to_wstring(from + 1) + L" to " +
            std::to_wstring(to + 1) + L".");
  }
  if (onPageReorder) onPageReorder(from, to);
  ResizeToContent();
  Repaint();
}

int LauncherWindow::PageSlideMs() const {
  // A screen switch is the quickest move the shutter makes: a touch under the open/close time,
  // clamped so it stays readable on the slowest setting and never dawdles.
  return std::clamp((animationDuration_ * 9) / 10, 120, 200);
}

LauncherWindow::SwitchFrame LauncherWindow::PageSwitch() const {
  SwitchFrame f;
  if (!pageSlideOn_) return f;
  f.on = true;
  f.dir = pageSlideDir_ >= 0 ? 1 : -1;
  const float ms = static_cast<float>(std::max(1, PageSlideMs()));
  const float elapsed = pageSlideHoldMs_ >= 0
                            ? static_cast<float>(pageSlideHoldMs_)
                            : static_cast<float>(GetTickCount64() - pageSlideStarted_);
  const float t = std::clamp(elapsed / ms, 0.0f, 1.0f);
  // Cubic ease-out carries the travel: the new screen is already most of the way in on the first
  // frame and settles softly, which is what makes the switch read as instant yet continuous.
  const float inv = 1.0f - t;
  f.eased = 1.0f - inv * inv * inv;
  f.arc = std::sin(3.14159265f * t);
  const Metrics metrics = ComputeMetrics();
  f.travel = 0.50f * static_cast<float>(metrics.panelRight - metrics.panelLeft);
  // The fades ride the same clock but finish early (the old screen is gone well before the move
  // ends, the new one is solid by halfway), so no frame ever shows an empty shutter.
  const float inT = std::clamp(t / 0.45f, 0.0f, 1.0f);
  f.alphaIn = inT * inT * (3.0f - 2.0f * inT);
  const float outT = std::clamp(t / 0.70f, 0.0f, 1.0f);
  f.alphaOut = 1.0f - outT * outT * (3.0f - 2.0f * outT);
  return f;
}

void LauncherWindow::AdvancePageSlide() {
  if (hwnd_ == nullptr) return;
  const bool done =
      !pageSlideOn_ ||
      (pageSlideHoldMs_ < 0 &&
       GetTickCount64() - pageSlideStarted_ >= static_cast<ULONGLONG>(PageSlideMs()));
  if (done) {
    const bool wasOn = pageSlideOn_;
    pageSlideOn_ = false;
    pageSlideOld_.clear();
    pageSlideOldScroll_ = 0;
    pageSlideHoldMs_ = -1;
    KillTimer(hwnd_, kPageSlideTimerId);
    if (wasOn && logger_) logger_(L"Screens: switch settled.");
  }
  Repaint();
}

int LauncherWindow::RowAt(POINT client) const {
  const Metrics metrics = ComputeMetrics();
  if (client.x < metrics.panelLeft || client.x >= metrics.panelRight || client.y < metrics.panelTop ||
      client.y >= metrics.panelBottom) {
    return -1;
  }
  if (items_.empty()) return -1;
  if (client.y < metrics.rowsTop || client.y >= metrics.rowsBottom) return -1;
  const int index = (client.y - metrics.rowsTop + scroll_) / std::max(1, metrics.rowHeight);
  if (index < 0 || index >= static_cast<int>(items_.size())) return -1;
  return index;
}

RECT LauncherWindow::RemoveButtonRect(const Metrics& metrics, int index) const {
  const int top = metrics.rowsTop + index * metrics.rowHeight - scroll_;
  const float s = metrics.scale;
  const int rowH = metrics.rowHeight;
  const int side = std::min(static_cast<int>(std::lround(28.0f * s)), rowH - Scale(10, dpi_));
  const int right = metrics.contentRight - static_cast<int>(std::lround(9.0f * s));
  const int y = top + (rowH - side) / 2;
  return RECT{right - side, y, right, y + side};
}

void LauncherWindow::DisarmRow() {
  if (armedIndex_ < 0 && minusPressedIndex_ < 0 && !minusHover_) return;
  armedIndex_ = -1;
  minusPressedIndex_ = -1;
  minusHover_ = false;
  Repaint();
}

void LauncherWindow::UpdateHoverFromCursor() {
  POINT cursor{};
  if (!GetCursorPos(&cursor)) return;
  POINT client = cursor;
  ScreenToClient(hwnd_, &client);
  const int index = RowAt(client);
  if (index != hoverIndex_) {
    hoverIndex_ = index;
    if (index >= 0) selectedIndex_ = index;
    Repaint();
  }
  // The minus button lives inside the armed row, so the row index alone cannot say whether the
  // pointer has reached it; the button gets its own hover state so it can light up.
  bool overMinus = false;
  if (armedIndex_ >= 0 && index == armedIndex_) {
    // Plain bounds test: IntersectRect writes into its first argument, so the earlier "nullptr as
    // destination" call always failed and the button never learned that the pointer was on it.
    const RECT rect = RemoveButtonRect(ComputeMetrics(), armedIndex_);
    overMinus = client.x >= rect.left && client.x < rect.right && client.y >= rect.top &&
                client.y < rect.bottom;
  }
  if (overMinus != minusHover_) {
    minusHover_ = overMinus;
    Repaint();
  }
}

LRESULT CALLBACK LauncherWindow::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    auto* self = static_cast<LauncherWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_ = hwnd;
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }
  auto* self = reinterpret_cast<LauncherWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self == nullptr) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT LauncherWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_SYSCOMMAND: {
      // Clicking a running app's taskbar button makes Explorer minimise or restore the window it
      // believes belongs to that app - which, while the panel is open, is this panel. That click
      // is the user asking for the shutter to be put away, so it must not simply be ignored.
      const UINT command = static_cast<UINT>(wParam) & 0xFFF0u;
      if (command == SC_MINIMIZE || command == SC_RESTORE || command == SC_MAXIMIZE) {
        if (command == SC_MINIMIZE && open_ && phase_ != Phase::Closing && closeOnOutsideClick_ &&
            !dragging_ && !pointerHeld_ && !previewMode_) {
          if (logger_) logger_(L"Close: the shell sent SC_MINIMIZE.");
          Close(true);
        }
        return 0;
      }
      break;
    }
    case WM_DROPFILES: {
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
      AcceptDroppedPaths(std::move(paths));
      return 0;
    }
    case WM_SIZE:
      if (wParam == SIZE_MINIMIZED) {
        // Never let the shutter become a minimised window nobody can get back to: close it.
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        if (open_ && phase_ != Phase::Closing && closeOnOutsideClick_ && !dragging_ &&
            !pointerHeld_ && !previewMode_) {
          if (logger_) logger_(L"Close: the shell minimised the panel.");
          Close(true);
        }
        return 0;
      }
      break;
    case WM_NCHITTEST: {
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(hwnd_, &pt);
      const Metrics metrics = ComputeMetrics();
      if (pt.x < metrics.panelLeft || pt.x >= metrics.panelRight || pt.y < metrics.panelTop ||
          pt.y >= metrics.panelBottom) {
        return HTTRANSPARENT;
      }
      return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
      if (beadDragFrom_ >= 0) {
        // A bead is in hand: the pointer drives the bead, nothing else on the panel.
        UpdateBeadDrag(GET_X_LPARAM(lParam));
        return 0;
      }
      if (!trackingLeave_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&track);
        trackingLeave_ = true;
      }
      if (addSheetOpen_) {
        // The sheet owns the pointer while it is up: its rows light up, nothing behind it does.
        const int hit = AddSheetItemAt(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        if (hit != addSheetHover_) {
          addSheetHover_ = hit;
          Repaint();
        }
        return 0;
      }
      {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const Metrics metrics = ComputeMetrics();
        if (metrics.pagerVisible) {
          const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight,
                          metrics.pagerBottom};
          const bool inside = PtInRect(&area, pt) != FALSE;
          const int hit =
              inside ? PagerHitTest(area, metrics.pageCount, settings_.pagerStyle, metrics.page, pt,
                                    metrics.scale, true)
                     : -1;
          if (inside != pagerHover_ || hit != pagerHoverIndex_) {
            pagerHover_ = inside;
            pagerHoverIndex_ = hit;
            Repaint();
          }
          if (inside) {
            // The strip owns the pointer: no row glow, no row drag behind it.
            if (hoverIndex_ != -1 || actionHover_ != -1) {
              hoverIndex_ = -1;
              actionHover_ = -1;
              Repaint();
            }
            return 0;
          }
        } else if (pagerHover_ || pagerHoverIndex_ != -1) {
          pagerHover_ = false;
          pagerHoverIndex_ = -1;
          Repaint();
        }
      }
      {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int action = ActionAt(pt);
        if (action >= 0) {
          if (!cardDragMoved_ && cardDragAction_ >= 0 &&
              std::abs(pt.y - cardDragStart_.y) >= Scale(18, dpi_)) {
            cardDragMoved_ = true;   // dragging the card to the other end of the shutter
          }
          if (actionHover_ != action || hoverIndex_ != -1) {
            actionHover_ = action;
            hoverIndex_ = -1;   // the list must not glow while the pointer is over the card
            Repaint();
          }
          return 0;
        }
        if (actionHover_ != -1) {
          actionHover_ = -1;
          Repaint();
        }
      }
      if (dragPending_) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const Metrics metrics = ComputeMetrics();
        dragPointerY_ = pt.y;
        const int dy = pt.y - dragStart_.y;
        if (!dragMoved_ && (dy > Scale(4, dpi_) || dy < -Scale(4, dpi_))) dragMoved_ = true;
        if (dragMoved_) {
          const int rowCount = static_cast<int>(items_.size());
          const float progress = DragProgressRows();
          const int wanted =
              std::clamp(dragFrom_ + static_cast<int>(std::lround(progress)), 0,
                         std::max(0, rowCount - 1));
          // Hysteresis: a row only claims the slot once the drag is clearly nearer it, otherwise the
          // target flickers between two rows while the pointer sits on the boundary.
          const float distanceToTarget =
              std::abs(progress - static_cast<float>(dragTo_ - dragFrom_));
          if (wanted != dragTo_ && distanceToTarget > 0.6f) dragTo_ = wanted;
          Repaint();
          return 0;
        }
      }
      UpdateHoverFromCursor();
      return 0;
    }
    case WM_MOUSELEAVE:
      trackingLeave_ = false;
      if (addSheetHover_ != -1) {
        addSheetHover_ = -1;
        Repaint();
      }
      if (hoverIndex_ != -1 || actionHover_ != -1 || pagerHover_) {
        hoverIndex_ = -1;
        actionHover_ = -1;
        pagerHover_ = false;
        pagerHoverIndex_ = -1;
        Repaint();
      }
      return 0;
    case WM_LBUTTONDOWN: {
      {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (GetTickCount64() < swallowPressUntil_) {
          if (logger_) {
            logger_(L"Pager: swallowed the press that followed a page switch, row would be " +
                    std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y));
          }
          return 0;
        }
        const Metrics metrics = ComputeMetrics();
        if (addSheetOpen_) {
          const int item = AddSheetItemAt(pt);
          if (item >= 0) {
            addSheetPressed_ = item;
            addSheetHover_ = item;
            Repaint();
            return 0;
          }
          const RECT sheet = AddSheetRect(metrics);
          if (PtInRect(&sheet, pt)) return 0;   // the sheet's own margin: keep it up
          const bool onPlus = ActionAt(pt) == 0;
          CloseAddSheet(true);
          // The + toggles the sheet shut; any other press puts it away and still counts.
          if (onPlus) return 0;
        }
        if (metrics.pagerVisible) {
          const RECT area{metrics.pagerLeft, metrics.pagerTop, metrics.pagerRight,
                          metrics.pagerBottom};
          // The strip's own band is the indicator's territory: the beads are a few pixels tall, and
          // a click in that band belongs to the nearest bead rather than the void.
          const RECT& band = metrics.pagerBand;
          if (logger_) {
            logger_(L"Pager: click at " + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) +
                    L" band 0," + std::to_wstring(band.top) + L"," +
                    std::to_wstring(band.right) + L"," + std::to_wstring(band.bottom) + L" strip " +
                    std::to_wstring(area.left) + L"," +
                    std::to_wstring(area.top) + L"," + std::to_wstring(area.right) + L"," +
                    std::to_wstring(area.bottom) + L", page " + std::to_wstring(metrics.page + 1) +
                    L" of " + std::to_wstring(metrics.pageCount));
          }
          if (PtInRect(&band, pt)) {
            // A click on the indicator switches page and leaves the shutter open, as a page strip
            // should: the whole point is to stay on the launcher while the list changes.
            const int hit = PagerHitTest(area, metrics.pageCount, settings_.pagerStyle, metrics.page,
                                         pt, metrics.scale, true);
            if (hit >= 0) {
              GoToPage(hit);
              ArmBeadDrag(hit, pt.x);
            } else if (settings_.pagerStyle == L"L" && !pagerHover_) {
              pagerHover_ = true;
              Repaint();
            }
            return 0;
          }
        }
        if (armedIndex_ >= 0) {
          const RECT minus = RemoveButtonRect(ComputeMetrics(), armedIndex_);
          if (PtInRect(&minus, pt)) {
            // Press on the glass minus: the release removes the row (WM_LBUTTONUP).
            minusPressedIndex_ = armedIndex_;
            Repaint();
            return 0;
          }
          // Any other click takes the minus away again.
          DisarmRow();
        }
        const int action = ActionAt(pt);
        if (action >= 0) {
          actionHover_ = action;
          cardDragAction_ = action;
          cardDragCell_ = -1;
          RECT pressed[4];
          ActionButtons(ComputeMetrics(), pressed);
          for (int cell = 0; cell < 4; ++cell) {
            if (PtInRect(&pressed[cell], pt)) cardDragCell_ = cell;
          }
          cardDragStart_ = pt;
          cardDragMoved_ = false;
          SetCapture(hwnd_);
          Repaint();
          return 0;
        }
      }
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      dragFrom_ = RowAt(pt);
      if (logger_) {
        logger_(L"Row: press at " + std::to_wstring(pt.x) + L"," + std::to_wstring(pt.y) +
                L" -> row " + std::to_wstring(dragFrom_) + L" of " + std::to_wstring(items_.size()));
      }
      dragTo_ = dragFrom_;
      dragPending_ = dragFrom_ >= 0;
      dragStart_ = pt;
      dragPointerY_ = pt.y;
      dragOriginY_ = pt.y;
      dragMoved_ = false;
      dragScrollOrigin_ = scroll_;
      dragPaintLogKey_ = -2147483647;
      hoverIndex_ = -1;  // the row in hand is the only thing that should read as active
      if (dragPending_) SetCapture(hwnd_);
      return 0;
    }
    case WM_LBUTTONUP: {
      if (beadDragFrom_ >= 0) {
        // Checked before the swallow window: the press that took the bead also switched pages, and
        // that window must not eat the release that drops it.
        FinishBeadDrag(false);
        return 0;
      }
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      if (GetTickCount64() < swallowPressUntil_) {
        // The release of the press that switched pages belongs to the bead, not to the row it now
        // happens to sit on.
        if (logger_) {
          logger_(L"Pager: swallowed the release after a page switch at " + std::to_wstring(pt.x) +
                  L"," + std::to_wstring(pt.y));
        }
        return 0;
      }
      if (addSheetPressed_ >= 0) {
        const int item = addSheetPressed_;
        addSheetPressed_ = -1;
        RECT rows[kAddSheetRows];
        AddSheetRows(ComputeMetrics(), rows);
        const bool inside = PtInRect(&rows[item], pt) != FALSE;
        CloseAddSheet(true);
        if (logger_) {
          logger_(L"Strip: add menu choice " + std::to_wstring(inside ? item : -1) + L".");
        }
        if (inside && onAddChoice) onAddChoice(item);
        return 0;
      }
      if (minusPressedIndex_ >= 0) {
        const int index = minusPressedIndex_;
        minusPressedIndex_ = -1;
        const RECT minus = RemoveButtonRect(ComputeMetrics(), index);
        const bool inside = PtInRect(&minus, pt) != FALSE;
        armedIndex_ = -1;
        minusHover_ = false;
        if (logger_) logger_(L"Shutter: minus pressed on row " + std::to_wstring(index) + L".");
        Repaint();
        if (inside && onRemoveItem && index >= 0 && index < static_cast<int>(items_.size())) {
          onRemoveItem(static_cast<size_t>(index));
        }
        return 0;
      }
      if (cardDragAction_ >= 0) {
        const int action = cardDragAction_;
        const bool moved = cardDragMoved_;
        cardDragAction_ = -1;
        const int pressedCell = cardDragCell_;
        cardDragMoved_ = false;
        actionHover_ = -1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        Repaint();
        if (moved) {
          RECT cells[4];
          ActionButtons(ComputeMetrics(), cells);
          for (int cell = 0; cell < 4; ++cell) {
            if (cell == pressedCell || pressedCell < 0) continue;
            if (!PtInRect(&cells[cell], pt)) continue;
            std::swap(actionOrder_[pressedCell], actionOrder_[cell]);
            if (onActionsReordered) onActionsReordered(actionOrder_);
            if (logger_) {
              logger_(L"Shutter: command order changed - " + std::to_wstring(actionOrder_[0]) +
                      L"," + std::to_wstring(actionOrder_[1]) + L"," +
                      std::to_wstring(actionOrder_[2]) + L"," +
                      std::to_wstring(actionOrder_[3]));
            }
            Repaint();
            break;
          }
          return 0;
        }
        if (action == 0) {
          // The "+" carries no command of its own: it drops open the add sheet, and a second
          // press folds it away again.
          if (addSheetOpen_) {
            CloseAddSheet(true);
          } else {
            OpenAddSheet();
          }
          return 0;
        }
        if (action >= 0 && onActionChoice) onActionChoice(action);
        return 0;
      }
      const int index = RowAt(pt);
      // A press that travelled is a drag, whether or not it landed on a different slot. Reading the
      // state before resetting it matters: a drag that ends where it began used to fall through to
      // the activation below and launch the app that was just being moved.
      const bool dragged = dragPending_ && dragMoved_;
      const int from = dragFrom_;
      const int to = dragTo_;
      const bool reordered = dragged && from >= 0 && to >= 0 && to != from;
      dragPending_ = false;
      dragMoved_ = false;
      dragFrom_ = -1;
      dragTo_ = -1;
      if (GetCapture() == hwnd_) ReleaseCapture();
      if (reordered) {
        // The list comes back through SetItems, which resets the scroll: after a drop the eye must
        // stay where the row was put, not jump to the top of the screen.
        const int keepScroll = scroll_;
        if (callbacks_.onReorder) {
          callbacks_.onReorder(static_cast<size_t>(from), static_cast<size_t>(to));
        }
        scroll_ = std::clamp(keepScroll, 0, ComputeMetrics().scrollMax);
        if (logger_) {
          logger_(L"Shutter: reorder " + std::to_wstring(from) + L" -> " + std::to_wstring(to) +
                  L", scroll kept at " + std::to_wstring(scroll_) + L".");
        }
        Repaint();
        return 0;
      }
      if (dragged) {
        // Dropped back where it started: no reorder, and emphatically no launch.
        Repaint();
        return 0;
      }
      if (index >= 0 && index == from && callbacks_.onActivate) {
        callbacks_.onActivate(static_cast<size_t>(index));
      }
      return 0;
    }
    case WM_CAPTURECHANGED:
      // Someone else took the pointer: drop the bead where it is instead of leaving it stuck.
      if (beadDragFrom_ >= 0) FinishBeadDrag(true);
      return 0;
    case WM_RBUTTONUP: {
      if (addSheetOpen_) {
        // A right-click puts the sheet away before it can arm anything behind it.
        CloseAddSheet(true);
        return 0;
      }
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      const int index = RowAt(pt);
      POINT screen = pt;
      ClientToScreen(hwnd_, &screen);
      if (index >= 0) {
        // A right-click arms the row and shows its glass minus; right-clicking the same row again
        // takes the minus away again. Nothing native is opened here: the entry menu belongs to the
        // full context menu, and calling it from this toggle is what made a small window flash open
        // and close on the second right-click.
        if (armedIndex_ == index) {
          if (logger_) logger_(L"Shutter: minus hidden on row " + std::to_wstring(index) + L".");
          DisarmRow();
          return 0;
        }
        armedIndex_ = index;
        minusPressedIndex_ = -1;
        minusHover_ = false;
        if (logger_) logger_(L"Shutter: minus shown on row " + std::to_wstring(index) + L".");
        UpdateHoverFromCursor();
        Repaint();
      } else if (callbacks_.onEmptyContextMenu) {
        callbacks_.onEmptyContextMenu(screen);
      }
      return 0;
    }
    case WM_MOUSEWHEEL: {
      const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
      if (delta == 0) return 0;
      // A held row takes the notch; a duplicate delivery of the same notch is ignored inside.
      if (HandleDragWheel(delta)) return 0;
      // The wheel only moves inside the screen that is on show; screens change by clicking a bead,
      // so a long list never spills over into the next screen by accident.
      const Metrics metrics = ComputeMetrics();
      const int step = std::max(1, metrics.rowHeight) * 2;
      const int next = std::clamp(scroll_ - (delta > 0 ? step : -step), 0, metrics.scrollMax);
      if (next != scroll_) {
        scroll_ = next;
        Repaint();
      }
      return 0;
    }
    case WM_KEYDOWN: {
      const int count = static_cast<int>(items_.size());
      switch (wParam) {
        case VK_ESCAPE:
          if (addSheetOpen_) {
            CloseAddSheet(true);
            return 0;
          }
          if (armedIndex_ >= 0) {
            DisarmRow();
            return 0;
          }
          if (closeOnEscape_) Close(true);
          return 0;
        case VK_PRIOR:
          GoToPage(ComputeMetrics().page - 1);
          return 0;
        case VK_NEXT:
          GoToPage(ComputeMetrics().page + 1);
          return 0;
        case VK_UP:
          if (count > 0) {
            selectedIndex_ = selectedIndex_ <= 0 ? 0 : selectedIndex_ - 1;
            hoverIndex_ = -1;
            const Metrics metrics = ComputeMetrics();
            const int top = metrics.rowsTop + selectedIndex_ * metrics.rowHeight - scroll_;
            if (top < metrics.rowsTop) scroll_ = std::max(0, scroll_ - (metrics.rowsTop - top));
            ClampScroll();
            Repaint();
          }
          return 0;
        case VK_DOWN:
          if (count > 0) {
            selectedIndex_ = selectedIndex_ >= count - 1 ? count - 1 : selectedIndex_ + 1;
            hoverIndex_ = -1;
            const Metrics metrics = ComputeMetrics();
            const int bottom = metrics.rowsTop + (selectedIndex_ + 1) * metrics.rowHeight - scroll_;
            if (bottom > metrics.rowsBottom) scroll_ += bottom - metrics.rowsBottom;
            ClampScroll();
            Repaint();
          }
          return 0;
        case VK_RETURN:
          if (selectedIndex_ >= 0 && selectedIndex_ < count && callbacks_.onActivate) {
            callbacks_.onActivate(static_cast<size_t>(selectedIndex_));
          }
          return 0;
        default:
          break;
      }
      break;
    }
    case WM_ACTIVATE:
      if (LOWORD(wParam) == WA_INACTIVE) {
        // Our own windows taking the foreground (the taskbar host, the settings window) must not
        // close the panel: the taskbar button toggles it, and closing here would turn the second
        // click on that button into a reopen.
        HWND foreground = GetForegroundWindow();
        DWORD foregroundPid = 0;
        if (foreground != nullptr) GetWindowThreadProcessId(foreground, &foregroundPid);
        if (foregroundPid == GetCurrentProcessId()) return 0;
        // The taskbar holding the foreground is not the user going somewhere else: the click that
        // opened this panel keeps bouncing the foreground back to the shell for a moment.
        if (IsShellChromeForeground(foreground)) return 0;
      }
      if (LOWORD(wParam) == WA_INACTIVE && open_ && phase_ != Phase::Closing &&
          closeOnOutsideClick_ && !dragging_ && !g_gestureActive && !pointerHeld_ &&
          !previewMode_) {
        if (logger_) logger_(L"Close: the panel was deactivated.");
        Close(true);
      }
      return 0;
    case kForegroundWatchMessage:
      if (open_ && phase_ != Phase::Closing && closeOnOutsideClick_ && !dragging_ &&
          !g_gestureActive && !pointerHeld_ && !previewMode_) {
        if (logger_) logger_(L"Close: another window took the foreground.");
        Close(true);
      }
      return 0;
    case kRelayoutMessage:
      ResizeToContent();
      return 0;
    case kOutsideInputMessage:
      // wParam 1 = Escape, handled even when outside clicks are disabled.
      // Escape first takes back an armed minus; only the next one closes the shutter.
      if (wParam == 1 && addSheetOpen_) {
        CloseAddSheet(true);
        return 0;
      }
      if (wParam == 1 && armedIndex_ >= 0) {
        DisarmRow();
        return 0;
      }
      if (open_ && phase_ != Phase::Closing && !dragging_ &&
          (wParam == 1 ? closeOnEscape_ : (closeOnOutsideClick_ && !previewMode_))) {
        lastOutsideCloseTick_ = GetTickCount64();
        if (logger_) logger_(wParam == 1 ? L"Close: Escape." : L"Close: click outside.");
        Close(true);
      }
      return 0;
    case kRepaintMessage:
      PaintNow();
      return 0;
    case WM_TIMER:
      if (wParam == kAnimationTimerId) {
        AnimationTick();
        return 0;
      }
      if (wParam == static_cast<WPARAM>(kThumbBendTimerId)) {
        AdvanceThumbBend();
        return 0;
      }
      if (wParam == static_cast<WPARAM>(kPageSlideTimerId)) {
        AdvancePageSlide();
        return 0;
      }
      if (wParam == kRefreshSpinTimerId) {
        if (GetTickCount64() - refreshSpinStart_ >= kRefreshSpinMs) {
          refreshSpinStart_ = 0;
          KillTimer(hwnd_, kRefreshSpinTimerId);
        }
        Repaint();
        return 0;
      }
      break;
    case WM_DPICHANGED:
      if (callbacks_.onLayoutNeeded) callbacks_.onLayoutNeeded();
      return 0;
    case WM_DISPLAYCHANGE:
      if (callbacks_.onLayoutNeeded) callbacks_.onLayoutNeeded();
      return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
      iconBitmaps_.clear();
      Repaint();
      return 0;
    case WM_ERASEBKGND:
      return 1;
    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}

}  // namespace tt
