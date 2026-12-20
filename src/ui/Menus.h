// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Native context menus and small modal prompts.
#pragma once

#include "core/AppEntry.h"

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace tt {

enum class MenuCommand : UINT {
  None = 0,
  Open = 1,
  OpenAsAdministrator = 2,
  Rename = 3,
  ChangeIcon = 4,
  OpenFileLocation = 5,
  RefreshIcon = 6,
  RemoveFromLauncher = 7,
  AddApplication = 20,
  AddFolder = 24,
  OpenSettings = 21,
  RefreshIcons = 22,
  ExitTaskTile = 23,
};

class Menus {
 public:
  static void EnableDarkModeIfPossible();
  static MenuCommand ShowEntryMenu(HWND owner, POINT screenPoint, const AppEntry& entry);
  static MenuCommand ShowTileMenu(HWND owner, POINT screenPoint, bool hasApplications);
  // The shutter's + button: applications/shortcuts and folders are picked separately because the
  // Windows file dialog cannot select both kinds in one go.
  static MenuCommand ShowAddMenu(HWND owner, POINT screenPoint);
  static MenuCommand ShowLauncherMenu(HWND owner, POINT screenPoint, bool hasApplications);
};

namespace dialogs {

bool PromptForText(HWND owner, const std::wstring& title, const std::wstring& initial,
                   std::wstring* result);
bool PickIconFile(HWND owner, std::wstring* path);
bool PickApplicationFiles(HWND owner, std::vector<std::wstring>* paths);
// Folder picker (multi-select): the folders become launcher entries that open in Explorer.
bool PickFolderPaths(HWND owner, std::vector<std::wstring>* paths);
bool PickAccentColor(HWND owner, unsigned* rgb);

// COLORREF is 0x00BBGGRR, the app stores colours as 0xRRGGBB. Mixing the two swaps red and blue,
// which is exactly what the colour picker used to do to the accent.
inline unsigned RgbFromColorRef(COLORREF value) {
  return (static_cast<unsigned>(GetRValue(value)) << 16) |
         (static_cast<unsigned>(GetGValue(value)) << 8) | static_cast<unsigned>(GetBValue(value));
}
inline COLORREF ColorRefFromRgb(unsigned rgb) {
  return RGB(static_cast<BYTE>((rgb >> 16) & 0xFF), static_cast<BYTE>((rgb >> 8) & 0xFF),
             static_cast<BYTE>(rgb & 0xFF));
}
void ShowInfo(HWND owner, const std::wstring& title, const std::wstring& message);
void ShowError(HWND owner, const std::wstring& title, const std::wstring& message);

}  // namespace dialogs

}  // namespace tt
