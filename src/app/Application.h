// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Application wiring: owns storage, model, windows and the message loop.
#pragma once

#include "core/AppEntry.h"
#include "core/Settings.h"
#include "platform/FullscreenWatcher.h"
#include "platform/IconStore.h"
#include "platform/PinThroughShell.h"
#include "platform/ShellLaunch.h"
#include "platform/SingleInstance.h"
#include "platform/TaskbarMonitor.h"
#include "platform/TaskbarPin.h"
#include "storage/DataStore.h"
#include "ui/LauncherWindow.h"
#include "ui/Menus.h"
#include "ui/SettingsWindow.h"
#include "ui/TileWindow.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <string>
#include <vector>

namespace tt {

class Application {
 public:
  Application() = default;
  Application(const Application&) = delete;
  Application& operator=(const Application&) = delete;
  ~Application();

  int Run(HINSTANCE instance, int showCommand);

 private:
  static LRESULT CALLBACK MessageWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  static LRESULT CALLBACK HostWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
  bool CreateMessageWindow();
  bool CreateTaskbarHostWindow();
  void UpdateTaskbarButton();
  // Unrolls the shutter beside its icon as a live preview for the settings window.
  void BeginSettingsPreview();
  // Writes any deferred settings change right now (on exit or when the settings window closes).
  void FlushPendingSettings();
  // An entry can outlive the screen it was sent to: shrinking the screen count leaves it on a
  // screen the shutter never shows, so pull it back to the last screen that still exists.
  void ClampAppPagesToScreens();
  // Puts rows that older builds named after a shortcut's description back to the shortcut's name.
  void RepairShortcutNames();
  void FinishPreview();
  // The shell told us the window behind the task button was activated or minimised. The click
  // itself is recognised by HandleRawMouse, so this only tidies the window state.
  void OnHostActivated();
  // Raw mouse input: the only reliable way to notice a click on our own task button, because the
  // shell stays silent while TaskTile is already in front.
  void HandleRawMouse(LPARAM lParam);
  // An invisible window that sits exactly on the taskbar icon: it is the only way a drag from
  // Explorer can reach a taskbar button, and while it is there the shell has no window of ours to
  // preview, so hovering the icon shows nothing at all.
  static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  bool CreateIconOverlay();
  void RepositionIconOverlay();
  void OnIconHover(bool hovering);
  void ToggleFromTaskbarClick(POINT screenPoint);
  void Shutdown();

  void Reposition();
  void RefreshLauncherItems();
  // Same list, but with every screen read as if `moveFrom` had been carried to `moveTo`:
  // the live preview while a bead is dragged. -1 leaves the pages alone.
  void RefreshLauncherItemsWith(int moveFrom, int moveTo);
  // A row index that came from the shutter is an index into the screen on show; this maps it back
  // to the one entry in apps_.
  int GlobalIndex(size_t local) const;
  // "Is this entry still installed?" costs a COM shortcut read and file I/O per entry. Asking on
  // every open froze the first frame for over a hundred milliseconds, so the answer is cached and
  // refreshed on a worker thread.
  void RequestBrokenFlagsRefresh();
  // Asks the shell where the button is, at most once every ten seconds.
  void MaybeRefreshButtonRect(unsigned long long minSpacingMs = 10000);
  // Pins TaskTile to the taskbar: the shell verb first, then the Start menu's own pin command.
  bool PinTaskbar(std::wstring* detail);
  // Runs "TaskTile.exe --pin-only" and waits for it: the automation then has no UI of ours in the way.
  bool RunPinHelper(std::wstring* detail);
  // TaskbarManager request from this process (Windows wants the foreground app to ask).
  bool PinViaManagerInProcess(std::wstring* detail);
  void ToggleLauncher();
  void ToggleLauncherAtPoint(POINT screenPoint);
  void OpenLauncher();
  void OpenLauncherAtPoint(POINT screenPoint);
  void ShowAddDialog(int page = -1);
  void EnsureTaskbarPresence();
  void CloseLauncher(bool animate);
  void ApplySettings(const Settings& settings, bool persist);
  void AddDroppedFiles(std::vector<std::wstring> paths, int page = -1);
  void ActivateItem(size_t index);
  void ShowItemMenu(size_t index, POINT screenPoint);
  void ShowTileMenu(POINT screenPoint);
  void ShowLauncherMenu(POINT screenPoint);
  void HandleEntryCommand(MenuCommand command, size_t index);
  void RemoveItem(size_t index);
  void RenameItem(size_t index);
  void ChangeIcon(size_t index);
  void RefreshIcons();
  void ClearIconCache();
  void UpdateTileVisibility();
  void SaveModel();
  void ShowSettingsWindow();
  // --settings-apps: the next ShowSettingsWindow() lands on that page (-1 = default).
  int openSettingsPage_ = -1;
  int testColourRounds_ = 0;   // --test-colours=N: exercise every picker on Appearance
  int openPickerForTest_ = -1; // --test-flyout: open the first picker and draw its flyout
  bool testLiveColour_ = false;   // --test-live-colour: prove the picker applies while it stays open
  bool testCustomFont_ = false;   // --test-custom-font
  bool testAddFont_ = false;      // --test-add-font
  int testFontSelect_ = -1;       // --test-font-select=N
  bool testChipSwap_ = false;     // --test-chip-swap
  bool testPagerGrid_ = false;    // --test-pager-grid
  bool testBeadColour_ = false;   // --test-bead-colour
  bool testBarCustom_ = false;    // --test-scrollbar-custom
  // Rotate accent mode: a slow hue drift driven by a timer.
  double accentHue_ = 0.0;
  ULONGLONG accentTick_ = 0;
  void UpdateAccentDrift();
  void SyncAccentDrift();
  // Fonts the user added: they live in <data>/Fonts and are registered privately at startup.
  void RegisterCustomFonts();
  std::wstring PickCustomFontFile();
  // The font files in <data>/Fonts as (family, file name) pairs, and the deleter behind the minus.
  std::vector<std::pair<std::wstring, std::wstring>> AddedFonts();
  void RemoveAddedFont(const std::wstring& family);
  void LogForeground(const wchar_t* where, BOOL ok);
  // Brings the settings window to the front after a request that came from another process.
  void ForceSettingsForeground();
  // "left,top right,bottom (WxH)" of the live preview shutter, for the geometry tests.
  std::wstring PreviewRect() const;
  void UpdateGlobalHotkey();
  void ReportLaunch(const LaunchOutcome& outcome);
  std::wstring StatsText() const;
  void Exit();

  HINSTANCE instance_ = nullptr;
  HWND messageWindow_ = nullptr;
  // Transparent off-screen window that exists only to own the TaskTile taskbar button.
  HWND hostWindow_ = nullptr;
  // A single taskbar click can reach the host window more than once (an activation plus a
  // minimise request for a window the user cannot see); only the first one may toggle.
  ULONGLONG lastToggleTick_ = 0;
  // Counts left-button presses. A click that opened or closed the shutter can come back to us as a
  // second activation request (an echo); telling an echo from the user's *next* click needs the
  // gesture, not a timer, because the next click may follow within a few hundred milliseconds.
  unsigned long long pressCount_ = 0;
  bool leftDown_ = false;
  ULONGLONG lastPressTick_ = 0;
  // When the shell's activation opened the shutter; the press that caused it arrives around then.
  ULONGLONG shellOpenTick_ = 0;
  ULONGLONG shutterOpenTick_ = 0;
  std::mutex brokenLock_;
  std::unordered_map<std::wstring, bool> brokenById_;
  // Ids of the entries handed to the shutter, in screen order: the shutter's row N is this[N].
  std::vector<std::wstring> pageIds_;
  ULONGLONG brokenTick_ = 0;
  std::atomic<bool> brokenRefreshing_{false};
  bool lastPressOnOwnButton_ = false;
  ULONGLONG lastOwnPressTick_ = 0;
  // True between a minimise the shell asked for and the restore that undoes it.
  bool hostMinimized_ = false;
  bool rawPressOnTaskbar_ = false;
  // A drag is in progress: the button is down and it did not go down on our own icon.
  bool rawDragWatch_ = false;
  ULONGLONG rawHoverTick_ = 0;
  POINT rawPressPoint_{};
  HWND overlayWindow_ = nullptr;
  ULONGLONG lastRectSyncTick_ = 0;
  ULONGLONG lastRectRequestTick_ = 0;
  DropTarget* overlayTarget_ = nullptr;
  bool rawToggledOnPress_ = false;
  // True from an explicit open (taskbar click, hotkey) until the shutter closes: a full-screen app
  // appearing in the background must not dismiss what the user just asked for.
  bool userOpenedShutter_ = false;
  bool settingsDirty_ = false;
  bool rawInputRegistered_ = false;
  // Where the pointer was when the input message was posted (MSG.pt), not where it is now.
  POINT rawMsgPoint_{};
  bool rawMsgPointValid_ = false;
  DataStore store_;
  Settings settings_{};
  AppList apps_;
  IconStore icons_;
  TaskbarMonitor monitor_;
  SingleInstance singleInstance_;
  FullscreenWatcher fullscreenWatcher_;
  TileWindow tile_;
  LauncherWindow launcher_;
  SettingsWindow settingsWindow_;

  HWND previousForeground_ = nullptr;
  bool fullscreen_ = false;
  bool shuttingDown_ = false;
  UINT taskbarCreatedMessage_ = 0;
  ULONGLONG lastResumeTick_ = 0;
};

}  // namespace tt
