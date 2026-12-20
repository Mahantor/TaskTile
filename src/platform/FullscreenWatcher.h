// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Foreground full-screen detection so the tile never covers a game or a video.
#pragma once

#include <windows.h>

#include <functional>

namespace tt {

class FullscreenWatcher {
 public:
  using Callback = std::function<void(bool fullscreen)>;

  // A WinEvent hook (out-of-context) on the foreground event: no polling, no
  // injection, and the callback is delivered on this thread's message loop.
  bool Start(Callback callback);
  void Stop();

  static bool IsFullscreenForeground();

 private:
  static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object,
                                    LONG child, DWORD thread, DWORD time);
  HWINEVENTHOOK hook_ = nullptr;
  Callback callback_;
};

}  // namespace tt
