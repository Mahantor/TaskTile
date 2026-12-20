// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Taskbar integration that Windows actually supports:
//  - a real .lnk shortcut (native icon size, survives restarts, works when TaskTile is closed)
//  - jump-list tasks on that shortcut (Add applications / Settings / Exit)
//  - a status check that reports whether the shortcut is pinned.
//
// Windows 11 deliberately blocks programmatic pinning: the shell verb "taskbarpin" is accepted
// and silently ignored, and clipboard/shortcut injection into the pinned folder is validated
// away by the XAML taskbar. The app therefore prepares everything and asks for one right-click.
#pragma once

#include <windows.h>

#include <string>

namespace tt {

class TaskbarPin {
 public:
  // Creates (or refreshes) TaskTile.lnk in the current user's Start Menu\Programs.
  static bool EnsureShortcut(std::wstring* shortcutPath, std::wstring* error);
  // Writes the launcher shortcut to an explicit path (used for the pinned-folder copy).
  static bool WriteShortcutTo(const std::wstring& path, std::wstring* error);
  // Best-effort: scans the pinned taskbar folder for a shortcut pointing at this executable.
  static bool IsPinnedToTaskbar();
  // Asks the shell to pin our shortcut. Windows 11 usually refuses programmatic pinning; the answer
  // says whether the shell accepted, and the caller checks IsPinnedToTaskbar() afterwards.
  static bool TryPinWithShellVerb(const std::wstring& shortcutPath);
  // Full attempt: make sure the shortcut exists, ask the shell to pin it, give the shell a moment,
  // then report the real state. `detail` says what happened, for the settings window and the log.
  static bool AttemptPin(std::wstring* detail);
  // The supported route: Windows.UI.Shell.TaskbarManager. Blocks while Windows shows its own
  // confirmation sheet, so call it from a worker thread, never from the UI thread.
  static bool RequestPinViaTaskbarManager(std::wstring* detail);
  // Opens Explorer with the shortcut selected so "Pin to taskbar" is one click away.
  static bool RevealShortcut(std::wstring* error);
  // Adds jump-list tasks to the shortcut (Add applications / Settings / Exit).
  static bool AddJumpListTasks(const std::wstring& exePath);
  // Gives every TaskTile shortcut (pinned, desktop, Start menu) the same AppUserModel.ID as the
  // process, so they all resolve to one taskbar button. Returns how many were repaired.
  static int RepairShortcutAppIds(const std::wstring& exePath);
  static std::wstring ShortcutPath();
};

}  // namespace tt
