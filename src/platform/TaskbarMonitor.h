// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Taskbar geometry detection and anchor maths for the tile and launcher.
#pragma once

#include "core/Settings.h"

#include <windows.h>

namespace tt {

enum class BarEdge { Unknown = -1, Left = 0, Top = 1, Right = 2, Bottom = 3 };

struct TaskbarState {
  bool valid = false;
  BarEdge edge = BarEdge::Bottom;
  RECT rect{};
  bool autoHide = false;
};

class TaskbarMonitor {
 public:
  // Queries the shell for the taskbar position plus the primary monitor work area.
  // Recomputes the tile rectangle from the given settings.
  void Refresh(HWND owner, const Settings& settings);

  const TaskbarState& Taskbar() const { return taskbar_; }
  const RECT& MonitorRect() const { return monitor_; }
  const RECT& WorkArea() const { return work_; }
  const RECT& TileRect() const { return tile_; }
  UINT Dpi() const { return dpi_; }
  BarEdge Edge() const { return taskbar_.edge; }

  // Launcher rectangle of `width` x `height` physical pixels, anchored to the tile
  // and clamped inside the work area.
  RECT LauncherRect(int width, int height) const;

 private:
  TaskbarState taskbar_;
  RECT monitor_{};
  RECT work_{};
  RECT tile_{};
  UINT dpi_ = 96;
};

}  // namespace tt
