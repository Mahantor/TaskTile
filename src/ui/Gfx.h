// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Direct2D/DirectWrite drawing helpers for the layered (per-pixel alpha) windows.
#pragma once

#include "platform/IconStore.h"

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace tt {

using Microsoft::WRL::ComPtr;

struct ColorF {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 1.0f;
};

// 0xRRGGBB plus alpha.
ColorF Rgba(unsigned rgb, float alpha);
ColorF MixColors(const ColorF& a, const ColorF& b, float t);
ColorF SetAlpha(ColorF color, float alpha);

class Gfx {
 public:
  static ID2D1Factory* D2D();
  static IDWriteFactory* DWrite();
  // align: 0 = leading, 1 = center, 2 = trailing. size in DIPs (= px at 96 DPI).
  static IDWriteTextFormat* Format(float sizeDip, int weight, int align);
  // Same, but the text wraps inside the layout box instead of running past its edge.
  static IDWriteTextFormat* FormatWrapped(float sizeDip, int weight, int align);
  // Rendered width of one line of text, for deciding whether a label has to wrap.
  static float MeasureTextWidth(const std::wstring& text, IDWriteTextFormat* format);
  // Draws text that wraps inside the rect. Builds its own layout, so wrapping cannot be lost to a
  // cached format that was created with NO_WRAP.
  static void DrawWrapped(ID2D1RenderTarget* rt, const std::wstring& text,
                          IDWriteTextFormat* format, const D2D1_RECT_F& rect, const ColorF& color);

  // Same, but for a named family from the system collection. family == nullptr or empty means the
  // embedded MiSans faces.
  static IDWriteTextFormat* FormatFamilyWrapped(const wchar_t* family, float sizeDip, int weight,
                                                int align, bool wrap);
  static IDWriteTextFormat* FormatFamily(const wchar_t* family, float sizeDip, int weight,
                                         int align);

  // The family used by every Format() call: empty keeps the embedded MiSans.
  static bool HasFamily(const std::wstring& family);
  // Every font family installed on this machine, sorted: the in-app font list uses this instead of
  // the Windows font dialog.
  static std::vector<std::wstring> InstalledFamilies();
  // Registers a font file for this process only and returns the family name it added, so the
  // settings window can select it. Empty means the file could not be registered.
  static std::wstring RegisterFontFile(const std::wstring& path);
  // The family name a font file declares, without registering it (empty when unreadable).
  static std::wstring FamilyForFile(const std::wstring& path);
  static void SetInterfaceFont(const std::wstring& family);
  static const std::wstring& InterfaceFont();
  static bool Init();
  // Human readable description of the typeface actually in use (logged at startup).
  static const std::wstring& FontStatus();
};

// A layered window back buffer: 32bpp DIB + a Direct2D DC render target. Drawn with
// premultiplied alpha and presented through UpdateLayeredWindow, which gives real
// rounded corners and translucency without DWM blur cost.
class LayerSurface {
 public:
  LayerSurface() = default;
  ~LayerSurface();
  LayerSurface(const LayerSurface&) = delete;
  LayerSurface& operator=(const LayerSurface&) = delete;

  bool Reset(HWND hwnd, int width, int height);
  bool BeginDraw();
  bool EndDraw(BYTE alpha = 255);
  // Pushes the buffer to the layered window at its current screen position.
  bool PresentAt(BYTE alpha = 255) const;
  void Release();

  ID2D1RenderTarget* Target() const { return target_.Get(); }
  int Width() const { return width_; }
  int Height() const { return height_; }
  HWND Window() const { return hwnd_; }

 private:
  HWND hwnd_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  HDC dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ oldBitmap_ = nullptr;
  void* bits_ = nullptr;
  bool drawing_ = false;
  ComPtr<ID2D1DCRenderTarget> target_;
};

void FillRoundRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius,
                   const ColorF& color);
void StrokeRoundRect(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius,
                     const ColorF& color, float thickness);
void DrawLabel(ID2D1RenderTarget* rt, const std::wstring& text, IDWriteTextFormat* format,
               const D2D1_RECT_F& rect, const ColorF& color, bool clip = true);
void DrawLabelEllipsized(ID2D1RenderTarget* rt, const std::wstring& text,
                         IDWriteTextFormat* format, const D2D1_RECT_F& rect, const ColorF& color);
D2D1_SIZE_F MeasureLabel(ID2D1RenderTarget* rt, const std::wstring& text, IDWriteTextFormat* format);
// Soft outer glow/shadow approximation: a few concentric rounded strokes.
void DrawSoftGlow(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float radius, float spread,
                  const ColorF& color, int layers = 6);
ComPtr<ID2D1Bitmap> BitmapFromPixels(ID2D1RenderTarget* rt, const IconPixels& pixels);

}  // namespace tt
