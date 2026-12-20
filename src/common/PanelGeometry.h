// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Where the shutter goes for a given anchor, size and taskbar geometry.
//
// Kept free of any window handle so the maths can be tested directly: the panel is centred on the
// icon it was unrolled from, and it has to stay centred when a setting changes its width.
#pragma once

#include "platform/TaskbarMonitor.h"

#include <windows.h>

#include <algorithm>

namespace tt {

inline int ScaleForDpi(int value, UINT dpi) {
  return dpi == 0 ? value : static_cast<int>(value * dpi / 96);
}

// screenPoint  the icon the panel is anchored to (screen coordinates)
// work         the monitor work area
// bar          the taskbar rectangle
// edge         which screen edge the taskbar sits on
inline RECT PanelRectFor(POINT screenPoint, int width, int height, const RECT& work,
                         const RECT& bar, BarEdge edge, UINT dpi) {
  const int margin = ScaleForDpi(8, dpi);
  const int gap = ScaleForDpi(6, dpi);

  int left = screenPoint.x - width / 2;
  const int minLeft = static_cast<int>(work.left) + margin;
  const int maxLeft = static_cast<int>(work.right) - width - margin;
  if (maxLeft > minLeft) {
    left = std::min(std::max(left, minLeft), maxLeft);
  } else {
    left = minLeft;
  }

  RECT panel{left, 0, left + width, 0};
  if (edge == BarEdge::Top) {
    panel.top = bar.bottom + gap;
    panel.bottom = panel.top + height;
  } else {
    panel.bottom = bar.top - gap;
    panel.top = panel.bottom - height;
  }
  if (panel.top < work.top + margin) {
    panel.top = work.top + margin;
    panel.bottom = panel.top + height;
  }
  if (panel.bottom > work.bottom - margin) {
    panel.bottom = work.bottom - margin;
    panel.top = panel.bottom - height;
  }
  return panel;
}

}  // namespace tt
