// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Launching, shortcut introspection and file-location helpers.
#pragma once

#include "core/AppEntry.h"

#include <windows.h>

#include <string>

namespace tt {

struct LaunchOutcome {
  bool ok = false;
  unsigned long error = 0;
  std::wstring message;
};

struct ShortcutInfo {
  bool resolved = false;
  std::wstring target;
  std::wstring arguments;
  std::wstring workingDir;
  std::wstring description;
  std::wstring iconPath;
  int iconIndex = 0;
};

class ShellLaunch {
 public:
  // Preserves shortcut parameters: .lnk files are handed to the shell intact.
  static LaunchOutcome Run(const AppEntry& entry, bool asAdministrator);
  static LaunchOutcome RevealInExplorer(const AppEntry& entry);
  static ShortcutInfo ReadShortcut(const std::wstring& lnkPath);
  static bool TargetExists(const AppEntry& entry);
};

}  // namespace tt
