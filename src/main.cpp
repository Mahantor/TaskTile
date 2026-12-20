// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "app/Application.h"

#include <commctrl.h>
#include <objbase.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windows.h>

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE previousInstance, PWSTR commandLine,
                      int showCommand) {
  (void)previousInstance;
  (void)commandLine;

  // The manifest already declares PerMonitorV2; this call keeps behaviour correct if
  // the executable is launched in an unusual host that ignores the manifest.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (FAILED(com)) return 2;

  // Drag and drop is OLE, not plain COM: without OleInitialize the shutter's RegisterDragDrop has
  // no OLE channel to receive IDropTarget calls, so a drop lands nowhere and silently vanishes.
  const HRESULT ole = OleInitialize(nullptr);

  // Matches the AppUserModel.ID stored in the shortcut, so the taskbar groups this process,
  // its pinned button and its jump-list tasks as one application.
  SetCurrentProcessExplicitAppUserModelID(L"TaskTile.Launcher");

  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
  InitCommonControlsEx(&controls);

  int exitCode = 0;
  {
    tt::Application application;
    exitCode = application.Run(instance, showCommand);
  }

  if (SUCCEEDED(ole)) OleUninitialize();
  CoUninitialize();
  return exitCode;
}
