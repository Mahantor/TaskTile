// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/FullscreenWatcher.h"

#include "common/Util.h"

#include <dwmapi.h>

#include <string>

namespace tt {
namespace {

FullscreenWatcher* g_active = nullptr;

bool IsShellWindow(HWND hwnd) {
  wchar_t className[64]{};
  if (GetClassNameW(hwnd, className, ARRAYSIZE(className)) == 0) return false;
  static const wchar_t* kShellClasses[] = {L"Progman",     L"WorkerW",      L"Shell_TrayWnd",
                                           L"Shell_SecondaryTrayWnd", L"Windows.UI.Core.CoreWindow",
                                           L"TaskTile.Tile", L"TaskTile.Launcher", L"TaskTile.Settings"};
  for (const wchar_t* candidate : kShellClasses) {
    if (_wcsicmp(className, candidate) == 0) return true;
  }
  return false;
}

}  // namespace

bool FullscreenWatcher::IsFullscreenForeground() {
  HWND foreground = GetForegroundWindow();
  if (foreground == nullptr || !IsWindowVisible(foreground) || IsIconic(foreground)) return false;
  if (IsShellWindow(foreground)) return false;

  // Cloaked windows (other virtual desktops, suspended UWP) are not really visible.
  DWORD cloaked = 0;
  if (SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
      cloaked != 0) {
    return false;
  }

  RECT windowRect{};
  if (!GetWindowRect(foreground, &windowRect)) return false;
  HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (!GetMonitorInfoW(monitor, &info)) return false;

  // Allow a few pixels of slack for windows that hide their frame in full screen.
  const int slack = 2;
  const RECT& m = info.rcMonitor;
  return windowRect.left <= m.left + slack && windowRect.top <= m.top + slack &&
         windowRect.right >= m.right - slack && windowRect.bottom >= m.bottom - slack;
}

void CALLBACK FullscreenWatcher::WinEventProc(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD,
                                              DWORD) {
  if (g_active == nullptr || event != EVENT_SYSTEM_FOREGROUND) return;
  if (g_active->callback_) g_active->callback_(IsFullscreenForeground());
}

bool FullscreenWatcher::Start(Callback callback) {
  Stop();
  callback_ = std::move(callback);
  g_active = this;
  hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0,
                          0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  return hook_ != nullptr;
}

void FullscreenWatcher::Stop() {
  if (hook_ != nullptr) {
    UnhookWinEvent(hook_);
    hook_ = nullptr;
  }
  if (g_active == this) g_active = nullptr;
  callback_ = nullptr;
}

}  // namespace tt
