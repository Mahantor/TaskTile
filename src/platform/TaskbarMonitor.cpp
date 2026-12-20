// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/TaskbarMonitor.h"

#include "common/Util.h"

#include <shellapi.h>

#include <algorithm>

namespace tt {
namespace {

RECT ShiftInside(RECT r, const RECT& bounds, int margin) {
  const int maxRight = bounds.right - margin;
  const int minLeft = bounds.left + margin;
  if (r.right > maxRight) {
    const int delta = r.right - maxRight;
    r.left -= delta;
    r.right -= delta;
  }
  if (r.left < minLeft) {
    const int delta = minLeft - r.left;
    r.left += delta;
    r.right += delta;
  }
  const int maxBottom = bounds.bottom - margin;
  const int minTop = bounds.top + margin;
  if (r.bottom > maxBottom) {
    const int delta = r.bottom - maxBottom;
    r.top -= delta;
    r.bottom -= delta;
  }
  if (r.top < minTop) {
    const int delta = minTop - r.top;
    r.top += delta;
    r.bottom += delta;
  }
  return r;
}

}  // namespace

void TaskbarMonitor::Refresh(HWND owner, const Settings& settings) {
  taskbar_ = TaskbarState{};

  APPBARDATA data{};
  data.cbSize = sizeof(data);
  data.hWnd = owner;
  if (SHAppBarMessage(ABM_GETTASKBARPOS, &data) != 0) {
    taskbar_.valid = true;
    taskbar_.rect = data.rc;
    switch (data.uEdge) {
      case ABE_LEFT: taskbar_.edge = BarEdge::Left; break;
      case ABE_TOP: taskbar_.edge = BarEdge::Top; break;
      case ABE_RIGHT: taskbar_.edge = BarEdge::Right; break;
      case ABE_BOTTOM: taskbar_.edge = BarEdge::Bottom; break;
      default: taskbar_.edge = BarEdge::Bottom; break;
    }
  }
  APPBARDATA state{};
  state.cbSize = sizeof(state);
  state.hWnd = owner;
  const UINT_PTR appbarState = SHAppBarMessage(ABM_GETSTATE, &state);
  taskbar_.autoHide = (appbarState & ABS_AUTOHIDE) != 0;

  POINT primary{0, 0};
  HMONITOR monitor = MonitorFromPoint(primary, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info)) {
    monitor_ = info.rcMonitor;
    work_ = info.rcWork;
  } else {
    monitor_ = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    work_ = monitor_;
  }
  dpi_ = DpiForMonitorSafe(monitor);

  if (!taskbar_.valid) {
    // Fall back to pure geometry: whatever the work area excludes is the taskbar.
    taskbar_.edge = BarEdge::Bottom;
    RECT rect = monitor_;
    if (work_.bottom < monitor_.bottom) {
      rect.top = work_.bottom;
      taskbar_.edge = BarEdge::Bottom;
    } else if (work_.top > monitor_.top) {
      rect.bottom = work_.top;
      taskbar_.edge = BarEdge::Top;
    } else if (work_.left > monitor_.left) {
      rect.right = work_.left;
      taskbar_.edge = BarEdge::Left;
    } else if (work_.right < monitor_.right) {
      rect.left = work_.right;
      taskbar_.edge = BarEdge::Right;
    } else {
      // Auto-hidden taskbar with a full work area: assume a 48px bottom bar.
      rect.top = monitor_.bottom - Scale(48, dpi_);
    }
    taskbar_.rect = rect;
  }

  if (!settings.automaticTaskbarDetection) {
    // Manual mode still uses the detected bar for anchoring, but the user's
    // offsets dominate the final placement.
  }

  const int tileW = Scale(settings.tileWidth, dpi_);
  const int tileH = Scale(settings.tileHeight, dpi_);
  const int gap = Scale(6, dpi_);
  const int inset = Scale(10, dpi_);

  RECT tile{0, 0, tileW, tileH};
  switch (taskbar_.edge) {
    case BarEdge::Top:
      tile.left = work_.right - tileW - inset;
      tile.top = taskbar_.rect.bottom + gap;
      break;
    case BarEdge::Left:
      tile.left = taskbar_.rect.right + gap;
      tile.top = work_.top + (work_.bottom - work_.top - tileH) / 2;
      break;
    case BarEdge::Right:
      tile.left = taskbar_.rect.left - tileW - gap;
      tile.top = work_.top + (work_.bottom - work_.top - tileH) / 2;
      break;
    case BarEdge::Bottom:
    default:
      tile.left = work_.right - tileW - inset;
      tile.top = taskbar_.rect.top - tileH - gap;
      break;
  }

  tile.right = tile.left + tileW;
  tile.bottom = tile.top + tileH;
  OffsetRect(&tile, Scale(settings.offsetX, dpi_), Scale(settings.offsetY, dpi_));
  tile_ = ShiftInside(tile, work_, Scale(2, dpi_));
}

RECT TaskbarMonitor::LauncherRect(int width, int height) const {
  const int gap = Scale(8, dpi_);
  const int margin = Scale(8, dpi_);
  RECT r{0, 0, width, height};

  switch (taskbar_.edge) {
    case BarEdge::Top:
      r.left = tile_.right - width;
      r.top = tile_.bottom + gap;
      break;
    case BarEdge::Left:
      r.left = tile_.right + gap;
      r.top = tile_.bottom - height;
      break;
    case BarEdge::Right:
      r.left = tile_.left - width - gap;
      r.top = tile_.bottom - height;
      break;
    case BarEdge::Bottom:
    default:
      r.left = tile_.right - width;
      r.top = tile_.top - height - gap;
      break;
  }
  r.right = r.left + width;
  r.bottom = r.top + height;

  // Keep the panel fully inside the work area; if it cannot fit above the tile,
  // slide it down (or clamp height) instead of leaving the screen.
  const int maxHeight = work_.bottom - work_.top - margin * 2;
  if (r.bottom - r.top > maxHeight) {
    r.bottom = r.top + maxHeight;
  }
  if (r.top < work_.top + margin) {
    const int delta = (work_.top + margin) - r.top;
    r.top += delta;
    r.bottom += delta;
    if (r.bottom > work_.bottom - margin) r.bottom = work_.bottom - margin;
  }
  if (r.bottom > work_.bottom - margin) {
    const int delta = r.bottom - (work_.bottom - margin);
    r.top -= delta;
    r.bottom -= delta;
  }
  if (r.left < work_.left + margin) {
    const int delta = (work_.left + margin) - r.left;
    r.left += delta;
    r.right += delta;
  }
  if (r.right > work_.right - margin) {
    const int delta = r.right - (work_.right - margin);
    r.left -= delta;
    r.right -= delta;
  }
  return r;
}

}  // namespace tt
