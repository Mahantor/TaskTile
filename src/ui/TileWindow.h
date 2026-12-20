// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// The always-available floating tile.
#pragma once

#include "core/Settings.h"
#include "platform/DropTarget.h"
#include "ui/Gfx.h"

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace tt {

class TileWindow {
 public:
  struct Callbacks {
    std::function<void()> onClick;
    std::function<void(POINT screenPoint)> onContextMenu;
    std::function<void(std::vector<std::wstring>)> onDrop;
    std::function<void()> onDragHover;   // a supported file is hovering the tile
    std::function<void()> onLayoutNeeded;  // DPI changed; reposition required
  };

  ~TileWindow();
  bool Create(HINSTANCE instance, Callbacks callbacks);
  void Destroy();

  HWND Hwnd() const { return hwnd_; }
  bool IsVisible() const { return visible_; }
  void Show();
  void Hide();

  void ApplyStyle(const Settings& settings);
  // `tileRect` is the logical tile body on screen, in physical pixels.
  void PlaceAt(const RECT& tileRect);
  void Repaint();

  UINT Dpi() const { return dpi_; }
  int BodyWidth() const { return body_.right - body_.left; }
  int BodyHeight() const { return body_.bottom - body_.top; }

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  void EnsureSurface();
  void Paint();
  void SetHover(float target);
  void AnimateTick();

  HWND hwnd_ = nullptr;
  HINSTANCE instance_ = nullptr;
  Callbacks callbacks_;
  DropTarget* dropTarget_ = nullptr;
  LayerSurface surface_;

  Settings settings_{};
  UINT dpi_ = 96;
  int padding_ = 0;  // glow margin inside the window
  RECT body_{};      // tile body in window coordinates
  POINT screenPosition_{0, 0};
  float hover_ = 0.0f;
  float hoverTarget_ = 0.0f;
  bool hovered_ = false;
  bool visible_ = false;
  bool trackingLeave_ = false;
  bool animating_ = false;
  bool dragging_ = false;
  UINT_PTR timer_ = 1;
};

}  // namespace tt
