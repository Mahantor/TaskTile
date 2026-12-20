// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Pinning through the shell's own UI.
//
// Windows 11 refuses the programmatic pin: the "taskbarpin" verb is accepted and then ignored, and a
// shortcut dropped into the pinned folder is not adopted by the shell. The only path that really
// registers a pin is the shell's own UI: open the Start menu, find the app, use "Pin to taskbar".
// That is what this does, through UI Automation - the same clicks the user would make, without
// guessing pixel positions.
#pragma once

#include <string>

namespace tt {

class PinThroughShell {
 public:
  // Opens the Start menu, searches for `appName`, and invokes "Pin to taskbar" on the result.
  // Returns true only when a pin actually appeared (the caller checks IsPinnedToTaskbar()).
  static bool PinFromStartMenu(const std::wstring& appName, std::wstring* detail,
                               bool dryRun = false);
  // Uses the taskbar button's own context menu: no Start menu, no typing, no focus change. A small
  // menu flashes for about a second - the closest thing to a silent pin that Windows 11 offers.
  static bool PinFromTaskbarButton(bool unpin, std::wstring* detail);
};

}  // namespace tt
