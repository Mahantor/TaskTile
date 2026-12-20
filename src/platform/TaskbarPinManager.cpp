// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// The supported way to pin a desktop app: Windows.UI.Shell.TaskbarManager.
//
// Windows shows its own confirmation sheet for RequestPinCurrentAppAsync - there is no silent mode,
// and that is by design. What this buys us over the alternatives: no Start menu automation, no
// explorer restart, no registry surgery, and a result Windows itself reports.
// The call runs on a dedicated MTA thread: our own thread is already an STA (it owns the window
// message loop), and asking WinRT to change that thread's apartment fails with RPC_E_CHANGED_MODE
// (0x80010106).
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Shell.h>

#include <windows.h>

#include <string>
#include <thread>

#include "platform/TaskbarPin.h"

namespace tt {

bool TaskbarPin::RequestPinViaTaskbarManager(std::wstring* detail) {
  std::wstring text;
  bool pinned = false;

  std::thread worker([&text, &pinned] {
    try {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      using winrt::Windows::UI::Shell::TaskbarManager;

      auto factory = winrt::try_get_activation_factory<
          TaskbarManager, winrt::Windows::UI::Shell::ITaskbarManagerDesktopAppSupportStatics>();
      if (!factory) {
        text = L"this Windows build has no desktop support for TaskbarManager";
        return;
      }
      auto manager = TaskbarManager::GetDefault();
      if (!manager) {
        text = L"TaskbarManager is unavailable";
        return;
      }
      if (!manager.IsPinningAllowed()) {
        text = L"pinning is blocked on this system (policy or taskbar settings)";
        return;
      }
      if (manager.IsCurrentAppPinnedAsync().get()) {
        text = L"already pinned";
        pinned = true;
        return;
      }
      const bool confirmed = manager.RequestPinCurrentAppAsync().get();
      text = confirmed ? L"pinned (Windows confirmed it)"
                       : L"Windows did not pin it (the request was dismissed)";
      pinned = confirmed;
    } catch (const winrt::hresult_error& error) {
      wchar_t code[16]{};
      swprintf_s(code, L"%08X", static_cast<unsigned>(error.code()));
      text = L"TaskbarManager refused: " + std::wstring(error.message()) + L" (0x" + code + L")";
    } catch (...) {
      text = L"TaskbarManager raised an unknown error";
    }
  });
  worker.join();

  if (detail) *detail = text;
  return pinned;
}

}  // namespace tt
