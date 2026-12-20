// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "ui/TileWindow.h"

#include "common/Util.h"
#include "platform/Theme.h"

#include <d2d1helper.h>
#include <windowsx.h>

#include <algorithm>

namespace tt {
namespace {

constexpr wchar_t kTileClass[] = L"TaskTile.Tile";
constexpr UINT_PTR kHoverTimerId = 1;

}  // namespace

TileWindow::~TileWindow() { Destroy(); }

bool TileWindow::Create(HINSTANCE instance, Callbacks callbacks) {
  instance_ = instance;
  callbacks_ = std::move(callbacks);

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = WndProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  wc.lpszClassName = kTileClass;
  if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                          kTileClass, L"TaskTile", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
                          instance, this);
  if (hwnd_ == nullptr) return false;

  dropTarget_ = DropTarget::Create(
      hwnd_,
      [this](std::vector<std::wstring> paths) {
        dragging_ = false;
        Repaint();
        if (callbacks_.onDrop) callbacks_.onDrop(std::move(paths));
      },
      [this](bool hovering) {
        dragging_ = hovering;
        Repaint();
        if (hovering && callbacks_.onDragHover) callbacks_.onDragHover();
      });
  return true;
}

void TileWindow::Destroy() {
  if (dropTarget_ != nullptr) {
    dropTarget_->Detach();
    dropTarget_->Release();
    dropTarget_ = nullptr;
  }
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kHoverTimerId);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  surface_.Release();
  visible_ = false;
}

void TileWindow::Show() {
  if (hwnd_ == nullptr || visible_) return;
  visible_ = true;
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  SetWindowPos(hwnd_, HWND_TOPMOST, screenPosition_.x, screenPosition_.y, surface_.Width(),
               surface_.Height(), SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
  surface_.PresentAt();
}

void TileWindow::Hide() {
  if (hwnd_ == nullptr || !visible_) return;
  visible_ = false;
  KillTimer(hwnd_, kHoverTimerId);
  animating_ = false;
  hovered_ = false;
  hover_ = 0.0f;
  hoverTarget_ = 0.0f;
  ShowWindow(hwnd_, SW_HIDE);
}

void TileWindow::ApplyStyle(const Settings& settings) {
  settings_ = settings;
  dpi_ = DpiForWindowSafe(hwnd_);
  padding_ = Scale(6, dpi_);
  const int tileW = Scale(settings.tileWidth, dpi_);
  const int tileH = Scale(settings.tileHeight, dpi_);
  body_ = RECT{padding_, padding_, padding_ + tileW, padding_ + tileH};
  EnsureSurface();
  Repaint();
}

void TileWindow::EnsureSurface() {
  if (hwnd_ == nullptr) return;
  const int width = (body_.right - body_.left) + padding_ * 2;
  const int height = (body_.bottom - body_.top) + padding_ * 2;
  surface_.Reset(hwnd_, width, height);
}

void TileWindow::PlaceAt(const RECT& tileRect) {
  if (hwnd_ == nullptr) return;
  const int padding = Scale(6, DpiForWindowSafe(hwnd_));
  padding_ = padding;
  const int tileW = tileRect.right - tileRect.left;
  const int tileH = tileRect.bottom - tileRect.top;
  body_ = RECT{padding, padding, padding + tileW, padding + tileH};
  screenPosition_.x = tileRect.left - padding;
  screenPosition_.y = tileRect.top - padding;

  const int width = tileW + padding * 2;
  const int height = tileH + padding * 2;
  const bool resized = surface_.Width() != width || surface_.Height() != height;
  surface_.Reset(hwnd_, width, height);
  if (hwnd_ == nullptr) return;
  SetWindowPos(hwnd_, visible_ ? HWND_TOPMOST : nullptr, screenPosition_.x, screenPosition_.y, width,
               height, SWP_NOACTIVATE | SWP_NOOWNERZORDER | (visible_ ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
  if (resized) Repaint();
}

void TileWindow::Repaint() {
  if (hwnd_ == nullptr) return;
  if (surface_.Width() == 0) EnsureSurface();
  if (!surface_.BeginDraw()) return;
  Paint();
  surface_.EndDraw();
}

void TileWindow::Paint() {
  ID2D1RenderTarget* rt = surface_.Target();
  const ThemePalette& palette = Theme::Instance().Palette();
  const float s = static_cast<float>(dpi_) / 96.0f;

  const D2D1_RECT_F body = D2D1::RectF(static_cast<float>(body_.left), static_cast<float>(body_.top),
                                       static_cast<float>(body_.right),
                                       static_cast<float>(body_.bottom));
  const float radius = std::min(std::min(static_cast<float>(settings_.cornerRadius) * s,
                                        body.bottom - body.top) / 2.0f,
                               (body.right - body.left) / 2.0f);

  const ColorF accent = Rgba(palette.accent, 1.0f);
  const float intensity = static_cast<float>(settings_.glowIntensity);
  const float hoverLift = 0.55f + 0.45f * hover_;

  if (settings_.glowEnabled && intensity > 0.01f) {
    DrawSoftGlow(rt, body, radius, static_cast<float>(padding_) * 0.95f,
                 SetAlpha(accent, 0.55f * intensity * hoverLift), 7);
  }

  // Body: accent-tinted translucent surface.
  const ColorF base = Rgba(palette.dark ? 0x1A1A1C : 0xFFFFFF, 1.0f);
  const ColorF fill = MixColors(base, accent, 0.62f + 0.18f * hover_);
  const float alpha = static_cast<float>(settings_.transparency) *
                      (dragging_ ? 1.0f : (0.82f + 0.14f * hover_));
  FillRoundRect(rt, body, radius, SetAlpha(fill, alpha));

  // Top edge highlight and a hairline border keep the tile crisp on any wallpaper.
  const D2D1_RECT_F inner = D2D1::RectF(body.left + 0.5f, body.top + 0.5f, body.right - 0.5f,
                                        body.bottom - 0.5f);
  StrokeRoundRect(rt, inner, radius, SetAlpha(ColorF{1, 1, 1, 1}, 0.16f + 0.09f * hover_), 1.0f);
  StrokeRoundRect(rt, D2D1::RectF(body.left, body.top, body.right, body.bottom), radius,
                  SetAlpha(ColorF{0, 0, 0, 1}, 0.18f), 1.0f);

  if (dragging_) {
    StrokeRoundRect(rt, D2D1::RectF(body.left + 1, body.top + 1, body.right - 1, body.bottom - 1),
                    radius, SetAlpha(ColorF{1, 1, 1, 1}, 0.85f), 2.0f);
  }

  // 2x2 dot glyph: the TaskTile mark.
  const float dot = 3.2f * s;
  const float gap = 2.4f * s;
  const float cx = (body.left + body.right) / 2.0f;
  const float cy = (body.top + body.bottom) / 2.0f;
  const float glyphAlpha = 0.9f;
  for (int row = 0; row < 2; ++row) {
    for (int col = 0; col < 2; ++col) {
      const float left = cx - dot - gap / 2.0f + col * (dot + gap);
      const float top = cy - dot - gap / 2.0f + row * (dot + gap);
      FillRoundRect(rt, D2D1::RectF(left, top, left + dot, top + dot), dot * 0.32f,
                    SetAlpha(ColorF{1, 1, 1, 1}, glyphAlpha));
    }
  }
}

void TileWindow::SetHover(float target) {
  hoverTarget_ = target;
  if (!animating_) {
    animating_ = true;
    SetTimer(hwnd_, kHoverTimerId, 15, nullptr);
  }
}

void TileWindow::AnimateTick() {
  if (settings_.animationEnabled) {
    const float step = 0.18f;
    if (hover_ < hoverTarget_) {
      hover_ = std::min(hoverTarget_, hover_ + step);
    } else if (hover_ > hoverTarget_) {
      hover_ = std::max(hoverTarget_, hover_ - step);
    }
  } else {
    hover_ = hoverTarget_;
  }
  Repaint();
  if (hover_ == hoverTarget_) {
    animating_ = false;
    KillTimer(hwnd_, kHoverTimerId);
  }
}

LRESULT CALLBACK TileWindow::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    auto* self = static_cast<TileWindow*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_ = hwnd;
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }
  auto* self = reinterpret_cast<TileWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self == nullptr) return DefWindowProcW(hwnd, message, wParam, lParam);
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT TileWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_NCHITTEST: {
      // Only the body is interactive; the glow margin lets clicks fall through.
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      POINT client = pt;
      ScreenToClient(hwnd_, &client);
      if (client.x < body_.left || client.x >= body_.right || client.y < body_.top ||
          client.y >= body_.bottom) {
        return HTTRANSPARENT;
      }
      return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
      if (!trackingLeave_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&track);
        trackingLeave_ = true;
      }
      if (!hovered_) {
        hovered_ = true;
        SetHover(1.0f);
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      trackingLeave_ = false;
      hovered_ = false;
      SetHover(0.0f);
      return 0;
    case WM_LBUTTONUP:
      if (callbacks_.onClick) callbacks_.onClick();
      return 0;
    case WM_RBUTTONUP: {
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ClientToScreen(hwnd_, &pt);
      if (callbacks_.onContextMenu) callbacks_.onContextMenu(pt);
      return 0;
    }
    case WM_TIMER:
      if (wParam == kHoverTimerId) {
        AnimateTick();
        return 0;
      }
      break;
    case WM_DPICHANGED:
      dpi_ = HIWORD(wParam);
      if (callbacks_.onLayoutNeeded) callbacks_.onLayoutNeeded();
      return 0;
    case WM_DISPLAYCHANGE:
      if (callbacks_.onLayoutNeeded) callbacks_.onLayoutNeeded();
      return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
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
