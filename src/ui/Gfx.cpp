// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include <fstream>
#include <iterator>
#include "ui/Gfx.h"

#include "common/Util.h"

#include <d2d1helper.h>
#include <dwrite_3.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace tt {
namespace {

ComPtr<ID2D1Factory> g_d2d;
ComPtr<IDWriteFactory> g_dwrite;
ComPtr<IDWriteFontCollection1> g_fontCollection;  // unused since the bundled faces were removed
std::vector<std::shared_ptr<std::vector<uint8_t>>> g_fontBlobs;
std::unordered_map<unsigned, ComPtr<IDWriteTextFormat>> g_formats;
std::wstring g_fontFamily;
std::wstring g_fontStatus = L"system fonts";
bool g_embeddedFonts = false;
bool g_initDone = false;

// Resource ids declared in resources/tasktile.rc.
constexpr int kFontRegular = 101;
constexpr int kFontMedium = 102;
constexpr int kFontSemibold = 103;

std::shared_ptr<std::vector<uint8_t>> LoadFontResource(int id) {
  HMODULE module = GetModuleHandleW(nullptr);
  HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
  if (resource == nullptr) return nullptr;
  const DWORD size = SizeofResource(module, resource);
  HGLOBAL handle = LoadResource(module, resource);
  if (handle == nullptr || size == 0) return nullptr;
  const void* data = LockResource(handle);
  if (data == nullptr) return nullptr;
  auto blob = std::make_shared<std::vector<uint8_t>>(size);
  std::memcpy(blob->data(), data, size);
  return blob;
}

bool LoadEmbeddedFonts(IDWriteFactory* dwrite) {
  ComPtr<IDWriteFactory5> factory5;
  if (FAILED(dwrite->QueryInterface(IID_PPV_ARGS(&factory5)))) {
    g_fontStatus = L"system fonts (DirectWrite 5 unavailable)";
    return false;
  }
  ComPtr<IDWriteInMemoryFontFileLoader> loader;
  HRESULT hr = factory5->CreateInMemoryFontFileLoader(&loader);
  if (FAILED(hr)) {
    g_fontStatus = L"system fonts (loader 0x" + std::to_wstring(hr) + L")";
    return false;
  }
  hr = factory5->RegisterFontFileLoader(loader.Get());
  if (FAILED(hr)) {
    g_fontStatus = L"system fonts (register 0x" + std::to_wstring(hr) + L")";
    return false;
  }

  ComPtr<IDWriteFontSetBuilder1> builder;
  hr = factory5->CreateFontSetBuilder(&builder);
  if (FAILED(hr)) {
    g_fontStatus = L"system fonts (builder 0x" + std::to_wstring(hr) + L")";
    return false;
  }

  int added = 0;
  bool loadFailed = false;
  for (int id : {kFontRegular, kFontMedium, kFontSemibold}) {
    auto blob = LoadFontResource(id);
    if (blob == nullptr) {
      loadFailed = true;
      continue;
    }
    ComPtr<IDWriteFontFile> file;
    hr = loader->CreateInMemoryFontFileReference(dwrite, blob->data(),
                                                 static_cast<UINT32>(blob->size()), nullptr, &file);
    if (FAILED(hr)) {
      loadFailed = true;
      continue;
    }
    if (FAILED(builder->AddFontFile(file.Get()))) {
      loadFailed = true;
      continue;
    }
    g_fontBlobs.push_back(std::move(blob));  // keep the bytes alive for the loader
    ++added;
  }
  if (added == 0) {
    g_fontStatus = loadFailed ? L"system fonts (font resource missing)" : L"system fonts (no faces)";
    return false;
  }

  ComPtr<IDWriteFontSet> fontSet;
  hr = builder->CreateFontSet(&fontSet);
  if (FAILED(hr)) {
    g_fontStatus = L"system fonts (fontset 0x" + std::to_wstring(hr) + L")";
    return false;
  }
  hr = factory5->CreateFontCollectionFromFontSet(fontSet.Get(), &g_fontCollection);
  if (FAILED(hr) || g_fontCollection == nullptr) {
    g_fontCollection.Reset();
    g_fontStatus = L"system fonts (collection 0x" + std::to_wstring(hr) + L")";
    return false;
  }

  UINT32 index = 0;
  BOOL exists = FALSE;
  hr = g_fontCollection->FindFamilyName(L"MiSans Latin", &index, &exists);
  if (FAILED(hr) || !exists) {
    // Report the family names the collection actually exposes, so a mismatch is obvious.
    std::wstring names;
    const UINT32 families = g_fontCollection->GetFontFamilyCount();
    for (UINT32 i = 0; i < families && i < 4; ++i) {
      ComPtr<IDWriteFontFamily> family;
      if (FAILED(g_fontCollection->GetFontFamily(i, &family)) || family == nullptr) continue;
      ComPtr<IDWriteLocalizedStrings> strings;
      if (FAILED(family->GetFamilyNames(&strings)) || strings == nullptr) continue;
      wchar_t buffer[128]{};
      if (SUCCEEDED(strings->GetString(0, buffer, ARRAYSIZE(buffer)))) {
        if (!names.empty()) names += L", ";
        names += buffer;
      }
    }
    g_fontCollection.Reset();
    g_fontStatus = L"system fonts (family not found; collection has [" + names + L"])";
    return false;
  }
  return true;
}

unsigned FormatKey(const wchar_t* family, float size, int weight, int align, bool wrap = false) {
  const unsigned sizeKey = static_cast<unsigned>(size * 8.0f);
  unsigned hash = 2166136261u;  // FNV-1a over the family name
  if (family != nullptr) {
    for (const wchar_t* p = family; *p != L'\0'; ++p) {
      hash = (hash ^ static_cast<unsigned>(*p)) * 16777619u;
    }
  }
  return (sizeKey << 8) ^ (static_cast<unsigned>(weight & 0xFF) << 4) ^
         (static_cast<unsigned>(align) | (wrap ? 0x100u : 0u)) ^ (hash & 0xFFFF0000u);
}

std::wstring PickFontFamily(IDWriteFactory* dwrite) {
  ComPtr<IDWriteFontCollection> collection;
  if (SUCCEEDED(dwrite->GetSystemFontCollection(&collection, FALSE)) && collection != nullptr) {
    const wchar_t* candidates[] = {L"Segoe UI Variable Text", L"Segoe UI", L"Tahoma"};
    for (const wchar_t* name : candidates) {
      UINT32 index = 0;
      BOOL exists = FALSE;
      if (SUCCEEDED(collection->FindFamilyName(name, &index, &exists)) && exists) return name;
    }
  }
  return L"Segoe UI";
}

// MiSans ships as three single-weight subsets; each weight is its own family name.
struct FontSelection {
  const wchar_t* family;
  DWRITE_FONT_WEIGHT weight;
};

FontSelection SelectionFor(int weight) {
  if (!g_embeddedFonts) {
    return FontSelection{g_fontFamily.c_str(), static_cast<DWRITE_FONT_WEIGHT>(weight)};
  }
  if (weight >= 560) return FontSelection{L"MiSans Latin Semibold", DWRITE_FONT_WEIGHT_SEMI_BOLD};
  if (weight >= 450) return FontSelection{L"MiSans Latin Medium", DWRITE_FONT_WEIGHT_MEDIUM};
  return FontSelection{L"MiSans Latin", DWRITE_FONT_WEIGHT_NORMAL};
}

D2D1_COLOR_F ToD2D(const ColorF& c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }

}  // namespace

ColorF Rgba(unsigned rgb, float alpha) {
  ColorF c;
  c.r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
  c.g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
  c.b = static_cast<float>(rgb & 0xFF) / 255.0f;
  c.a = alpha;
  return c;
}

ColorF MixColors(const ColorF& a, const ColorF& b, float t) {
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  ColorF out;
  out.r = a.r + (b.r - a.r) * t;
  out.g = a.g + (b.g - a.g) * t;
  out.b = a.b + (b.b - a.b) * t;
  out.a = a.a + (b.a - a.a) * t;
  return out;
}

ColorF SetAlpha(ColorF color, float alpha) {
  color.a = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
  return color;
}

bool Gfx::Init() {
  if (g_initDone) return g_d2d != nullptr && g_dwrite != nullptr;
  g_initDone = true;
  D2D1_FACTORY_OPTIONS options{};
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory),
                               &options, reinterpret_cast<void**>(g_d2d.GetAddressOf())))) {
    g_d2d.Reset();
  }
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(g_dwrite.GetAddressOf())))) {
    g_dwrite.Reset();
  }
  if (g_dwrite != nullptr) {
    // The bundled MiSans faces were removed with the redesign: the interface uses an installed
    // family, and a family the user drops into the data folder is registered before this point.
    g_embeddedFonts = false;
    g_fontFamily = PickFontFamily(g_dwrite.Get());
    g_fontStatus = L"installed family: " + g_fontFamily;
  }
  return g_d2d != nullptr && g_dwrite != nullptr;
}

const std::wstring& Gfx::FontStatus() { return g_fontStatus; }

ID2D1Factory* Gfx::D2D() {
  Init();
  return g_d2d.Get();
}

IDWriteFactory* Gfx::DWrite() {
  Init();
  return g_dwrite.Get();
}

IDWriteTextFormat* Gfx::FormatFamily(const wchar_t* family, float sizeDip, int weight, int align) {
  return FormatFamilyWrapped(family, sizeDip, weight, align, false);
}

IDWriteTextFormat* Gfx::FormatFamilyWrapped(const wchar_t* family, float sizeDip, int weight,
                                           int align, bool wrap) {
  if (!Init()) return nullptr;
  const wchar_t* requested = (family != nullptr && family[0] != L'\0') ? family : nullptr;
  const unsigned key = FormatKey(requested, sizeDip, weight, align, wrap);
  const auto cached = g_formats.find(key);
  if (cached != g_formats.end()) return cached->second.Get();

  ComPtr<IDWriteTextFormat> format;
  if (requested == nullptr) {
    const FontSelection selection = SelectionFor(weight);
    if (FAILED(g_dwrite->CreateTextFormat(selection.family, g_fontCollection.Get(), selection.weight,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         sizeDip, L"", &format))) {
      return nullptr;
    }
  } else {
    // A named family comes from the machine's own fonts; the weight the caller asked for is mapped
    // onto the real weight classes so a bold label still looks bold in a system face.
    const DWRITE_FONT_WEIGHT real =
        weight >= 560 ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                      : (weight >= 450 ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
    ComPtr<IDWriteFontCollection> system;
    IDWriteFontCollection* collection = nullptr;
    if (SUCCEEDED(g_dwrite->GetSystemFontCollection(&system, FALSE)) && system) {
      collection = system.Get();
    }
    if (FAILED(g_dwrite->CreateTextFormat(requested, collection, real, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, sizeDip, L"", &format)) ||
        !format) {
      // Unknown family: fall back to the embedded faces rather than to no text at all.
      const FontSelection selection = SelectionFor(weight);
      if (FAILED(g_dwrite->CreateTextFormat(selection.family, g_fontCollection.Get(),
                                            selection.weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, sizeDip, L"", &format))) {
        return nullptr;
      }
    }
  }
  format->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
  format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  switch (align) {
    case 1: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); break;
    case 2: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING); break;
    default: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); break;
  }
  g_formats.emplace(key, format);
  return format.Get();
}

IDWriteTextFormat* Gfx::FormatWrapped(float sizeDip, int weight, int align) {
  const std::wstring& family = InterfaceFont();
  return FormatFamilyWrapped(family.empty() ? nullptr : family.c_str(), sizeDip, weight, align, true);
}

void Gfx::DrawWrapped(ID2D1RenderTarget* rt, const std::wstring& text,
                      IDWriteTextFormat* format, const D2D1_RECT_F& rect, const ColorF& color) {
  if (rt == nullptr || format == nullptr || text.empty()) return;
  if (g_dwrite == nullptr) return;
  const float width = std::max(8.0f, rect.right - rect.left);
  const float height = std::max(8.0f, rect.bottom - rect.top);
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(g_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                        width, height, &layout)) ||
      layout == nullptr) {
    return;
  }
  layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(ToD2D(color), &brush))) return;
  rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush.Get(),
                     D2D1_DRAW_TEXT_OPTIONS_NONE);
}

float Gfx::MeasureTextWidth(const std::wstring& text, IDWriteTextFormat* format) {
  if (!Init() || g_dwrite == nullptr || format == nullptr || text.empty()) return 0.0f;
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(g_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                        10000.0f, 1000.0f, &layout)) ||
      layout == nullptr) {
    return 0.0f;
  }
  DWRITE_TEXT_METRICS metrics{};
  if (FAILED(layout->GetMetrics(&metrics))) return 0.0f;
  return metrics.widthIncludingTrailingWhitespace;
}

IDWriteTextFormat* Gfx::Format(float sizeDip, int weight, int align) {
  const std::wstring& family = InterfaceFont();
  return FormatFamily(family.empty() ? nullptr : family.c_str(), sizeDip, weight, align);
}

namespace {

std::vector<std::wstring> CollectFamilies(bool refresh) {
  std::vector<std::wstring> names;
  if (!Gfx::Init() || Gfx::DWrite() == nullptr) return names;
  ComPtr<IDWriteFontCollection> collection;
  if (FAILED(Gfx::DWrite()->GetSystemFontCollection(&collection, refresh ? TRUE : FALSE)) ||
      collection == nullptr) {
    return names;
  }
  const UINT32 count = collection->GetFontFamilyCount();
  names.reserve(count);
  for (UINT32 i = 0; i < count; ++i) {
    ComPtr<IDWriteFontFamily> family;
    if (FAILED(collection->GetFontFamily(i, &family)) || family == nullptr) continue;
    ComPtr<IDWriteLocalizedStrings> labels;
    if (FAILED(family->GetFamilyNames(&labels)) || labels == nullptr) continue;
    UINT32 index = 0;
    BOOL exists = FALSE;
    labels->FindLocaleName(L"en-us", &index, &exists);
    if (!exists) index = 0;
    wchar_t buffer[128]{};
    if (FAILED(labels->GetString(index, buffer, 128))) continue;
    names.emplace_back(buffer);
  }
  std::sort(names.begin(), names.end());
  names.erase(std::unique(names.begin(), names.end()), names.end());
  return names;
}

}  // namespace

std::vector<std::wstring> Gfx::InstalledFamilies() { return CollectFamilies(false); }

namespace {
std::wstring FamilyNameFromFile(const std::wstring& path);
}

std::wstring Gfx::RegisterFontFile(const std::wstring& path) {
  if (!Init()) return std::wstring();
  const std::vector<std::wstring> before = CollectFamilies(true);
  if (AddFontResourceExW(path.c_str(), FR_PRIVATE, nullptr) == 0) return std::wstring();
  const std::vector<std::wstring> after = CollectFamilies(true);
  for (const std::wstring& family : after) {
    bool known = false;
    for (const std::wstring& old : before) {
      if (old == family) known = true;
    }
    if (!known) return family;   // the family this file introduced
  }
  // The family was already installed, so nothing new appeared: read the file's name table instead.
  return FamilyNameFromFile(path);
}

namespace {

// Minimal sfnt 'name' table reader: enough to learn a font file's family name when the file did not
// introduce a new family (it was already installed).
std::wstring FamilyNameFromFile(const std::wstring& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return std::wstring();
  std::vector<unsigned char> data((std::istreambuf_iterator<char>(stream)),
                                  std::istreambuf_iterator<char>());
  if (data.size() < 12) return std::wstring();
  auto u16 = [&](size_t at) -> unsigned {
    if (at + 1 >= data.size()) return 0;
    return (static_cast<unsigned>(data[at]) << 8) | data[at + 1];
  };
  auto u32 = [&](size_t at) -> unsigned {
    if (at + 3 >= data.size()) return 0;
    return (static_cast<unsigned>(data[at]) << 24) | (static_cast<unsigned>(data[at + 1]) << 16) |
           (static_cast<unsigned>(data[at + 2]) << 8) | data[at + 3];
  };
  const unsigned tables = u16(4);
  size_t nameOffset = 0;
  for (unsigned i = 0; i < tables; ++i) {
    const size_t record = 12 + static_cast<size_t>(i) * 16;
    if (record + 16 > data.size()) break;
    if (data[record] == 'n' && data[record + 1] == 'a' && data[record + 2] == 'm' &&
        data[record + 3] == 'e') {
      nameOffset = u32(record + 8);
      break;
    }
  }
  if (nameOffset == 0 || nameOffset + 6 > data.size()) return std::wstring();
  const unsigned count = u16(nameOffset + 2);
  const size_t strings = nameOffset + u16(nameOffset + 4);
  std::wstring best;
  for (unsigned i = 0; i < count; ++i) {
    const size_t record = nameOffset + 6 + static_cast<size_t>(i) * 12;
    if (record + 12 > data.size()) break;
    const unsigned platform = u16(record);
    const unsigned nameId = u16(record + 6);
    const unsigned length = u16(record + 8);
    const size_t offset = strings + u16(record + 10);
    if (offset + length > data.size()) continue;
    if (nameId != 1 && nameId != 16) continue;
    std::wstring candidate;
    if (platform == 3 || platform == 0) {   // UTF-16 big endian
      for (unsigned c = 0; c + 1 < length; c += 2) {
        candidate.push_back(static_cast<wchar_t>((data[offset + c] << 8) | data[offset + c + 1]));
      }
    } else {   // single byte
      for (unsigned c = 0; c < length; ++c) {
        candidate.push_back(static_cast<wchar_t>(data[offset + c]));
      }
    }
    if (candidate.empty()) continue;
    if (nameId == 16) return candidate;         // typographic family wins
    if (best.empty()) best = candidate;
  }
  return best;
}

}  // namespace

std::wstring Gfx::FamilyForFile(const std::wstring& path) {
  return FamilyNameFromFile(path);
}

bool Gfx::HasFamily(const std::wstring& family) {
  if (!Init() || family.empty()) return false;
  ComPtr<IDWriteFontCollection> collection;
  if (FAILED(g_dwrite->GetSystemFontCollection(&collection, FALSE)) || !collection) return false;
  UINT32 index = 0;
  BOOL exists = FALSE;
  return SUCCEEDED(collection->FindFamilyName(family.c_str(), &index, &exists)) && exists != FALSE;
}

namespace {
std::wstring& InterfaceFamilyStorage() {
  static std::wstring family;
  return family;
}
}  // namespace

void Gfx::SetInterfaceFont(const std::wstring& family) {
  if (InterfaceFamilyStorage() == family) return;
  InterfaceFamilyStorage() = family;
  // Do NOT clear the cache here. Formats are keyed by family already, so the old ones are simply no
  // longer looked up - and clearing released pointers that a paint or a click handler could still
  // be holding, which crashed the app when the font was switched quickly.
  if (g_formats.size() > 512) g_formats.clear();   // keep memory bounded, but only when idle
}

const std::wstring& Gfx::InterfaceFont() { return InterfaceFamilyStorage(); }

LayerSurface::~LayerSurface() { Release(); }

void LayerSurface::Release() {
  target_.Reset();
  if (dc_ != nullptr) {
    if (oldBitmap_ != nullptr) SelectObject(dc_, oldBitmap_);
    DeleteDC(dc_);
    dc_ = nullptr;
    oldBitmap_ = nullptr;
  }
  if (bitmap_ != nullptr) {
    DeleteObject(bitmap_);
    bitmap_ = nullptr;
  }
  bits_ = nullptr;
  width_ = 0;
  height_ = 0;
  drawing_ = false;
}

bool LayerSurface::Reset(HWND hwnd, int width, int height) {
  if (width <= 0 || height <= 0) return false;
  if (hwnd_ == hwnd && width_ == width && height_ == height && target_ != nullptr) return true;

  if (hwnd_ != hwnd) Release();
  hwnd_ = hwnd;
  target_.Reset();

  if (dc_ == nullptr) {
    dc_ = CreateCompatibleDC(nullptr);
    if (dc_ == nullptr) return false;
  }

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;  // top-down
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;

  if (bitmap_ != nullptr && (width_ != width || height_ != height)) {
    if (oldBitmap_ != nullptr) SelectObject(dc_, oldBitmap_);
    DeleteObject(bitmap_);
    bitmap_ = nullptr;
    oldBitmap_ = nullptr;
  }
  if (bitmap_ == nullptr) {
    bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (bitmap_ == nullptr) {
      Release();
      return false;
    }
    oldBitmap_ = SelectObject(dc_, bitmap_);
  }
  width_ = width;
  height_ = height;

  if (Gfx::D2D() == nullptr) return false;
  const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_DEFAULT,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f,
      D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
  if (FAILED(Gfx::D2D()->CreateDCRenderTarget(&props, &target_))) {
    target_.Reset();
    return false;
  }
  target_->SetTransform(D2D1::Matrix3x2F::Identity());
  return true;
}

bool LayerSurface::BeginDraw() {
  if (target_ == nullptr || dc_ == nullptr || drawing_) return false;
  const RECT rect{0, 0, width_, height_};
  if (FAILED(target_->BindDC(dc_, &rect))) return false;
  target_->BeginDraw();
  target_->SetTransform(D2D1::Matrix3x2F::Identity());
  target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
  drawing_ = true;
  return true;
}

bool LayerSurface::EndDraw(BYTE alpha) {
  if (!drawing_ || target_ == nullptr) return false;
  drawing_ = false;
  const HRESULT hr = target_->EndDraw();
  if (FAILED(hr)) return false;
  return PresentAt(alpha);
}

bool LayerSurface::PresentAt(BYTE alpha) const {
  if (hwnd_ == nullptr || dc_ == nullptr) return false;
  BLENDFUNCTION blend{};
  blend.BlendOp = AC_SRC_OVER;
  blend.SourceConstantAlpha = alpha;
  blend.AlphaFormat = AC_SRC_ALPHA;
  POINT source{0, 0};
  SIZE size{width_, height_};
  // pptDst is null on purpose: the window is positioned with SetWindowPos and must
  // not be moved by the paint.
  return UpdateLayeredWindow(hwnd_, nullptr, nullptr, &size, dc_, &source, 0, &blend, ULW_ALPHA) !=
         FALSE;
}

void FillRoundRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius,
                   const ColorF& color) {
  if (rt == nullptr) return;
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(ToD2D(color), &brush))) return;
  const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(rect, radius, radius);
  rt->FillRoundedRectangle(rounded, brush.Get());
}

void StrokeRoundRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius,
                     const ColorF& color, float thickness) {
  if (rt == nullptr) return;
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(ToD2D(color), &brush))) return;
  const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(rect, radius, radius);
  rt->DrawRoundedRectangle(rounded, brush.Get(), thickness);
}

void DrawLabel(ID2D1RenderTarget* rt, const std::wstring& text, IDWriteTextFormat* format,
               const D2D1_RECT_F& rect, const ColorF& color, bool clip) {
  if (rt == nullptr || format == nullptr || text.empty()) return;
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(ToD2D(color), &brush))) return;
  const D2D1_POINT_2F origin = D2D1::Point2F(rect.left, rect.top);
  if (clip) {
    const D2D1_RECT_F clipRect = rect;
    rt->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_ALIASED);
    rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush.Get(),
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
    rt->PopAxisAlignedClip();
  } else {
    rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush.Get(),
                  D2D1_DRAW_TEXT_OPTIONS_NONE);
  }
  (void)origin;
}

// A single line that does not fit is cut with an ellipsis: a list of file names has entries the
// row cannot show, and a hard clip mid-glyph reads as a rendering fault rather than as "more text".
void DrawLabelEllipsized(ID2D1RenderTarget* rt, const std::wstring& text, IDWriteTextFormat* format,
                         const D2D1_RECT_F& rect, const ColorF& color) {
  if (rt == nullptr || format == nullptr || text.empty()) return;
  if (!Gfx::Init()) return;
  const float width = rect.right - rect.left;
  const float height = rect.bottom - rect.top;
  if (width <= 1.0f || height <= 1.0f) return;
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(Gfx::DWrite()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                             width, height, &layout)) ||
      layout == nullptr) {
    DrawLabel(rt, text, format, rect, color);
    return;
  }
  ComPtr<IDWriteInlineObject> ellipsis;
  if (SUCCEEDED(Gfx::DWrite()->CreateEllipsisTrimmingSign(format, &ellipsis)) && ellipsis) {
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    layout->SetTrimming(&trimming, ellipsis.Get());
  }
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(ToD2D(color), &brush))) return;
  rt->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush.Get(),
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

D2D1_SIZE_F MeasureLabel(ID2D1RenderTarget* rt, const std::wstring& text,
                         IDWriteTextFormat* format) {
  if (rt == nullptr || format == nullptr || text.empty()) return D2D1::SizeF(0, 0);
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(Gfx::DWrite()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                             format, 4096.0f, 4096.0f, &layout))) {
    return D2D1::SizeF(0, 0);
  }
  DWRITE_TEXT_METRICS metrics{};
  layout->GetMetrics(&metrics);
  return D2D1::SizeF(metrics.widthIncludingTrailingWhitespace, metrics.height);
}

void DrawSoftGlow(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius, float spread,
                  const ColorF& color, int layers) {
  if (rt == nullptr || layers <= 0) return;
  for (int i = layers; i >= 1; --i) {
    const float t = static_cast<float>(i) / static_cast<float>(layers);
    const float inflate = spread * t;
    const D2D1_RECT_F layer = D2D1::RectF(rect.left - inflate, rect.top - inflate,
                                          rect.right + inflate, rect.bottom + inflate);
    const float alpha = color.a * (1.0f - t) * (1.0f - t) * 0.6f;
    if (alpha <= 0.002f) continue;
    StrokeRoundRect(rt, layer, radius + inflate * 0.8f, SetAlpha(color, alpha),
                    1.0f + spread * 0.22f);
  }
}

ComPtr<ID2D1Bitmap> BitmapFromPixels(ID2D1RenderTarget* rt, const IconPixels& pixels) {
  ComPtr<ID2D1Bitmap> bitmap;
  if (rt == nullptr || !pixels.Valid()) return bitmap;
  const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
  const D2D1_SIZE_U size = D2D1::SizeU(static_cast<UINT32>(pixels.width),
                                       static_cast<UINT32>(pixels.height));
  if (FAILED(rt->CreateBitmap(size, pixels.bgra.data(),
                              static_cast<UINT32>(pixels.width) * 4, props, &bitmap))) {
    bitmap.Reset();
  }
  return bitmap;
}

}  // namespace tt
