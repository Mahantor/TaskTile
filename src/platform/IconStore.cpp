// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/IconStore.h"

#include "common/Util.h"

#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>

namespace tt {
namespace {

using Microsoft::WRL::ComPtr;

std::string CacheKey(const std::wstring& path, int iconIndex, int sizePx) {
  return Narrow(ToLower(path)) + "#" + std::to_string(iconIndex) + "#" + std::to_string(sizePx);
}

bool PixelsFromHBitmap(HBITMAP bitmap, IconPixels* out) {
  BITMAP bm{};
  if (GetObjectW(bitmap, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) return false;
  if (bm.bmWidth > 512 || bm.bmHeight > 512) return false;

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = bm.bmWidth;
  info.bmiHeader.biHeight = -bm.bmHeight;  // top-down
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;

  out->width = bm.bmWidth;
  out->height = bm.bmHeight;
  out->bgra.assign(static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight), 0);

  HDC dc = GetDC(nullptr);
  const int copied = GetDIBits(dc, bitmap, 0, static_cast<UINT>(bm.bmHeight), out->bgra.data(), &info,
                               DIB_RGB_COLORS);
  ReleaseDC(nullptr, dc);
  if (copied == 0) return false;

  // Some shell icon bitmaps arrive without an alpha channel; treat those as opaque.
  bool hasAlpha = false;
  for (uint32_t pixel : out->bgra) {
    if ((pixel >> 24) != 0) {
      hasAlpha = true;
      break;
    }
  }
  for (uint32_t& pixel : out->bgra) {
    const unsigned a = hasAlpha ? (pixel >> 24) : 255u;
    if (a == 0) {
      pixel = 0;
      continue;
    }
    const unsigned r = pixel & 0xFF;
    const unsigned g = (pixel >> 8) & 0xFF;
    const unsigned b = (pixel >> 16) & 0xFF;
    // BGRA storage with straight alpha -> premultiplied.
    const unsigned pr = (r * a + 127) / 255;
    const unsigned pg = (g * a + 127) / 255;
    const unsigned pb = (b * a + 127) / 255;
    pixel = (a << 24) | (pb << 16) | (pg << 8) | pr;
  }
  return out->Valid();
}

}  // namespace

IconPixels ExtractIconPixels(const std::wstring& path, int iconIndex, int sizePx) {
  IconPixels pixels;
  if (path.empty() || sizePx <= 0) return pixels;

  ComPtr<IShellItemImageFactory> factory;
  const HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory));
  if (SUCCEEDED(hr) && factory != nullptr) {
    SIZE size{sizePx, sizePx};
    HBITMAP bitmap = nullptr;
    if (SUCCEEDED(factory->GetImage(size, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bitmap)) &&
        bitmap != nullptr) {
      const bool ok = PixelsFromHBitmap(bitmap, &pixels);
      DeleteObject(bitmap);
      if (ok) return pixels;
    }
  }

  // Fallback: classic icon extraction (no reliable alpha, rendered over nothing).
  HICON icon = nullptr;
  if (ExtractIconExW(path.c_str(), iconIndex, &icon, nullptr, 1) == 0 || icon == nullptr) {
    SHFILEINFOW info{};
    if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info),
                       SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES) != 0) {
      icon = info.hIcon;
    }
  }
  if (icon == nullptr) return pixels;

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = sizePx;
  info.bmiHeader.biHeight = -sizePx;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  HBITMAP dib = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (dib != nullptr && bits != nullptr) {
    HGDIOBJ old = SelectObject(dc, dib);
    std::memset(bits, 0, static_cast<size_t>(sizePx) * static_cast<size_t>(sizePx) * 4);
    DrawIconEx(dc, 0, 0, icon, sizePx, sizePx, 0, nullptr, DI_NORMAL);
    pixels.width = sizePx;
    pixels.height = sizePx;
    pixels.bgra.assign(static_cast<uint32_t*>(bits),
                       static_cast<uint32_t*>(bits) + static_cast<size_t>(sizePx) * sizePx);
    SelectObject(dc, old);
    DeleteObject(dib);
    for (uint32_t& pixel : pixels.bgra) {
      const unsigned a = pixel >> 24;
      if (a == 0) {
        pixel = 0;
      } else {
        const unsigned r = pixel & 0xFF, g = (pixel >> 8) & 0xFF, b = (pixel >> 16) & 0xFF;
        pixel = (a << 24) | (((b * a + 127) / 255) << 16) | (((g * a + 127) / 255) << 8) |
                ((r * a + 127) / 255);
      }
    }
  }
  DeleteDC(dc);
  ReleaseDC(nullptr, screen);
  DestroyIcon(icon);
  return pixels;
}

void IconStore::Configure(bool enabled, int maxEntries) {
  enabled_ = enabled;
  limit_ = static_cast<size_t>(maxEntries < 8 ? 8 : (maxEntries > 1024 ? 1024 : maxEntries));
  if (!enabled_) Clear();
  Trim();
}

void IconStore::Clear() {
  map_.clear();
  order_.clear();
}

void IconStore::Invalidate(const std::wstring& path) {
  const std::string prefix = Narrow(ToLower(path)) + "#";
  for (auto it = map_.begin(); it != map_.end();) {
    if (it->first.rfind(prefix, 0) == 0) {
      order_.erase(it->second.order);
      it = map_.erase(it);
    } else {
      ++it;
    }
  }
}

void IconStore::Trim() {
  while (map_.size() > limit_ && !order_.empty()) {
    const std::string victim = order_.back();
    order_.pop_back();
    map_.erase(victim);
  }
}

const IconPixels* IconStore::Get(const std::wstring& path, int iconIndex, int sizePx) {
  // With the cache switched off the icon must still be drawn: it is simply extracted on every
  // request instead of being kept. Returning nullptr here blanked every row in the panel.
  if (path.empty() || sizePx <= 0) return nullptr;
  if (sizePx > 256) sizePx = 256;
  const std::string key = CacheKey(path, iconIndex, sizePx);

  auto found = map_.find(key);
  if (found != map_.end()) {
    order_.erase(found->second.order);
    order_.push_front(key);
    found->second.order = order_.begin();
    return &found->second.pixels;
  }

  IconPixels pixels = ExtractIconPixels(path, iconIndex, sizePx);
  if (!pixels.Valid()) return nullptr;
  if (!enabled_) {
    scratch_ = std::move(pixels);
    return &scratch_;
  }
  order_.push_front(key);
  auto item = map_.emplace(key, Item{std::move(pixels), order_.begin()});
  Trim();
  return &item.first->second.pixels;
}

}  // namespace tt
