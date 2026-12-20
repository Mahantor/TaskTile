// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "app/Application.h"

#include "common/Util.h"
#include "platform/StartupRegistrar.h"
#include "platform/TaskbarButton.h"
#include "platform/Theme.h"
#include "ui/Menus.h"
#include "ui/Pager.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <filesystem>

namespace tt {
namespace {

// A background process cannot simply call SetForegroundWindow: Windows keeps the foreground lock
// with whoever has it. Attaching to that thread's input queue lifts the lock for the duration.
void ForceForeground(HWND window) {
  if (window == nullptr) return;
  const HWND foreground = GetForegroundWindow();
  const DWORD foregroundThread =
      foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
  const DWORD thisThread = GetCurrentThreadId();
  if (foregroundThread != 0 && foregroundThread != thisThread) {
    AttachThreadInput(foregroundThread, thisThread, TRUE);
  }
  BringWindowToTop(window);
  SetForegroundWindow(window);
  SetFocus(window);
  if (foregroundThread != 0 && foregroundThread != thisThread) {
    AttachThreadInput(foregroundThread, thisThread, FALSE);
  }
}

}  // namespace
namespace {

constexpr wchar_t kMessageClass[] = L"TaskTile.Message";
constexpr wchar_t kMutexName[] = L"Local\\TaskTile.SingleInstance";
constexpr UINT kShowMessage = WM_APP + 1;
constexpr UINT kAddMessage = WM_APP + 2;
constexpr UINT kSettingsMessage = WM_APP + 3;
// A background check of "is the entry still installed?" finished.
constexpr UINT kBrokenFlagsMessage = WM_APP + 23;
// "TaskTile.exe --pin": try to pin now and log the real answer.
constexpr UINT kPinMessage = WM_APP + 24;
// "TaskTile.exe --pin-manager": the request runs inside the foreground process (support/testing).
constexpr UINT kPinManagerMessage = WM_APP + 26;
// "TaskTile.exe --unpin": remove the pin through the same UI route (support/testing).
constexpr UINT kUnpinMessage = WM_APP + 25;
constexpr UINT kQuitMessage = WM_APP + 4;
constexpr wchar_t kSettingsRowId[] = L"@settings";
constexpr int kHotkeyId = 1;
// Ctrl+Alt+Comma opens the settings window: a path that does not depend on any popup menu.
constexpr int kSettingsHotkeyId = 2;

// A window only has a taskbar button while it is visible, so TaskTile parks a fully transparent
// window off-screen for as long as the process runs: clicking that button is what unrolls the
// launcher, even though Windows never lets a program pin itself. Because the window belongs to the
// same AppUserModelID as the shortcut, the button and the pinned shortcut are one and the same.
constexpr wchar_t kHostClass[] = L"TaskTile.Host";
constexpr int kHostSize = 8;
constexpr int kHostParkX = -32000;
// Clicking an icon that launches a second instance is reported to us as --show; if the same click
// just dismissed the panel through an outside click, that request is an echo and is ignored.
// How long after a press on our own button an activation echo is still expected. Only the echo of
// that same click is swallowed; a later click is always honoured.
constexpr ULONGLONG kOwnPressEchoMs = 400;
// A press arriving this soon after the previous one cannot be a second human click.
constexpr ULONGLONG kChatterPressMs = 8;
// A press this soon after the shell's own activation is the same physical click.
constexpr ULONGLONG kShellOpenEchoMs = 300;
// The same physical click can still be delivered twice within a few milliseconds. Anything a person
// can produce is faster than this: clicking twice a second is normal, and a guard bigger than this
// makes every second click look dead.
constexpr ULONGLONG kToggleCooldownMs = 120;
// How long a dragged item has to rest on the icon before the shutter opens for it.
constexpr ULONGLONG kDragHoverDelayMs = 250;
// Keeps the invisible drop overlay sitting exactly on the taskbar icon.
constexpr UINT_PTR kSaveSettingsTimerId = 5;
// Focus moves between the settings window and the preview shutter as the user clicks beads, and at
// WM_ACTIVATE time the incoming window is not settled yet: decide a beat later instead.
constexpr UINT_PTR kPreviewFocusTimerId = 9;
constexpr UINT_PTR kAccentDriftTimerId = 6;

// HSV (0..1 hue) to 0xRRGGBB, for the rotating accent.
unsigned AccentFromHue(double hue) {
  const double h = hue - std::floor(hue);
  const double s = 0.78, v = 0.85;
  const double c = v * s;
  const double x = c * (1.0 - std::fabs(std::fmod(h * 6.0, 2.0) - 1.0));
  const double m = v - c;
  double r = 0, g = 0, b = 0;
  const int sector = static_cast<int>(h * 6.0);
  switch (sector) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
  }
  return ((static_cast<unsigned>(std::lround((r + m) * 255.0)) & 0xFF) << 16) |
         ((static_cast<unsigned>(std::lround((g + m) * 255.0)) & 0xFF) << 8) |
         (static_cast<unsigned>(std::lround((b + m) * 255.0)) & 0xFF);
}
constexpr UINT kSaveSettingsDelayMs = 400;
constexpr UINT_PTR kOverlayFollowTimerId = 3;
constexpr UINT kOverlayFollowIntervalMs = 400;
// UI Automation puts the shell to work, so a refresh is a rare, deliberate act.
constexpr ULONGLONG kRectRequestSpacingMs = 10000;
// While a button is held, watches for a dragged item coming to rest on the icon.
constexpr UINT_PTR kDragWatchTimerId = 4;
constexpr UINT kDragWatchIntervalMs = 60;

enum class LaunchCommand {
  Show,
  Startup,
  Add,
  Settings,
  SettingsPage,   // --settings-page=N / --settings-apps: open the settings window on a page
  Quit,
  Pin,
  PinOnly,
  PinProbe,
  PinManager,
  Unpin
};

// The pinned shortcut uses --show, the Run key uses --startup, and the jump-list tasks use
// --add / --settings / --quit.
LaunchCommand ParseLaunchCommand(const wchar_t* commandLine) {
  if (commandLine == nullptr) return LaunchCommand::Show;
  const std::wstring line = commandLine;
  auto has = [&line](const wchar_t* token) { return line.find(token) != std::wstring::npos; };
  if (has(L"--test-pager-grid")) return LaunchCommand::Settings;   // the design grid page
  if (has(L"--test-beads")) return LaunchCommand::Show;   // click every bead in turn
  if (has(L"--test-bead-drag=")) return LaunchCommand::Show;  // carry one bead onto another slot
  if (has(L"--test-strip-add=")) return LaunchCommand::Show;  // click a command-bar cell
  if (has(L"--test-add-sheet=")) return LaunchCommand::Show;  // pick a row of the add sheet
  if (has(L"--test-bead-colour")) return LaunchCommand::SettingsPage;
  if (has(L"--test-wheel=")) return LaunchCommand::Show;   // wheel must not change screens
  if (has(L"--test-wheel-drag=")) return LaunchCommand::Show;  // drag a row with the wheel
  if (has(L"--test-wheel-hold=")) return LaunchCommand::Show;  // same, but keep it in the air
  if (has(L"--test-wheel-still=")) return LaunchCommand::Show;  // wheel without moving the pointer
  if (has(L"--test-wheel-still-hold=")) return LaunchCommand::Show;  // ... and keep the row up
  if (has(L"--test-bead-offset=")) return LaunchCommand::Show;  // near-miss bead click
  if (has(L"--test-page-grow=")) return LaunchCommand::Show;  // bead press after growth
  if (has(L"--test-pager=")) return LaunchCommand::Show;   // click a page of the indicator
  if (has(L"--test-page-switch=")) return LaunchCommand::Show;  // switch screens, freeze mid-way
  if (has(L"--test-remove-at=")) return LaunchCommand::Show;    // remove a row at the foot
  if (has(L"--test-screens=")) return LaunchCommand::Settings;   // click the two screen rows
  if (has(L"--test-screen-op=")) return LaunchCommand::SettingsPage;  // screen rows of the apps page
  if (has(L"--test-app-drag=")) return LaunchCommand::SettingsPage;   // drag a row of the apps list
  if (has(L"--test-app-hold=")) return LaunchCommand::SettingsPage;   // drag without releasing
  if (has(L"--test-placement")) return LaunchCommand::Settings;  // click the bead placement toggle
  if (has(L"--test-badge=")) return LaunchCommand::Settings;     // click a row's screen badge
  if (has(L"--startup")) return LaunchCommand::Startup;
  if (has(L"--add")) return LaunchCommand::Add;
  // The specific flag first: --settings is a prefix of --settings-apps.
  if (has(L"--test-add-font")) return LaunchCommand::SettingsPage;   // click a font row's + button
  if (has(L"--test-font-select=")) return LaunchCommand::SettingsPage;  // pick a font option
  if (has(L"--test-chip-swap")) return LaunchCommand::SettingsPage;    // animate a command swap
  if (has(L"--test-min-settings")) return LaunchCommand::Settings;   // icon click restores it
  if (has(L"--test-preview-click")) return LaunchCommand::Settings;  // icon click with preview open
  if (has(L"--test-scrollbar-custom")) return LaunchCommand::SettingsPage;   // switch the bar to Custom
  if (has(L"--test-custom-font")) return LaunchCommand::Settings;   // exercise the font dialog
  if (has(L"--test-flyout")) return LaunchCommand::SettingsPage;    // open a picker flyout
  if (has(L"--test-live-colour")) return LaunchCommand::SettingsPage;   // click a swatch, picker stays open
  if (has(L"--test-colours")) return LaunchCommand::SettingsPage;   // a headless picker test
  if (has(L"--test-clear-cache")) return LaunchCommand::SettingsPage;  // click Clear icon cache
  if (has(L"--settings-page")) return LaunchCommand::SettingsPage;
  if (has(L"--settings-apps")) return LaunchCommand::SettingsPage;
  if (has(L"--settings")) return LaunchCommand::Settings;
  // --pin-only must be tested first: "--pin" is a prefix of it.
  if (has(L"--pin-probe")) return LaunchCommand::PinProbe;
  if (has(L"--pin-only")) return LaunchCommand::PinOnly;
  if (has(L"--pin-manager")) return LaunchCommand::PinManager;
  if (has(L"--pin")) return LaunchCommand::Pin;
  if (has(L"--unpin")) return LaunchCommand::Unpin;
  if (has(L"--quit")) return LaunchCommand::Quit;
  return LaunchCommand::Show;
}

POINT CursorPosition() {
  POINT pt{0, 0};
  GetCursorPos(&pt);
  return pt;
}

std::wstring Join(const std::vector<std::wstring>& lines, const wchar_t* separator) {
  std::wstring out;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i != 0) out += separator;
    out += lines[i];
  }
  return out;
}

}  // namespace

Application::~Application() = default;

int Application::Run(HINSTANCE instance, int showCommand) {
  (void)showCommand;
  instance_ = instance;

  const LaunchCommand command = ParseLaunchCommand(GetCommandLineW());

  if (command == LaunchCommand::PinOnly || command == LaunchCommand::PinProbe) {
    // A windowless helper: the settings button starts this so the automation runs with no overlay
    // of ours on the taskbar and nothing to steal the foreground from it.
    std::wstring initError;
    if (!store_.Init(&initError)) return 1;
    settings_ = store_.LoadSettings();
    SettingsSanitize(settings_);
    std::wstring detail;
    if (ParseLaunchCommand(GetCommandLineW()) == LaunchCommand::PinProbe) {
      PinThroughShell::PinFromStartMenu(L"TaskTile", &detail, true);
      store_.Log(L"Taskbar pin probe: " + detail);
      return 0;
    }
    const bool pinnedNow = PinTaskbar(&detail);
    store_.Log(std::wstring(L"Taskbar pin (helper): ") + (pinnedNow ? L"pinned" : L"not pinned") +
               L" - " + detail);
    return pinnedNow ? 0 : 1;
  }

  // A test run must be able to stand beside the user's own copy (the single-instance mutex is
  // per session), so --test-instance skips that check and nothing else.
  const bool testInstance = wcsstr(GetCommandLineW(), L"--test-instance") != nullptr;
  if (!testInstance && !singleInstance_.Acquire(kMutexName)) {
    // Hand the request to the running copy, then leave. Clicking the pinned icon while the
    // process is already alive must feel like activating an app, not launching a second one.
    // A second launch (Start menu, jump list, desktop shortcut) has to reach the running copy; if
    // it cannot, the request is lost and the user sees nothing happen at all.
    HWND existing = FindWindowW(kMessageClass, nullptr);
    if (existing == nullptr) {
      for (int attempt = 0; attempt < 25 && existing == nullptr; ++attempt) {
        Sleep(40);
        existing = FindWindowW(kMessageClass, nullptr);
      }
    }
    if (existing != nullptr) {
      store_.Log(L"Second instance asked the running copy for: " + std::to_wstring(static_cast<int>(command)));
      UINT message = kShowMessage;
      if (command == LaunchCommand::Add) message = kAddMessage;
      else if (command == LaunchCommand::Settings) message = kSettingsMessage;
      else if (command == LaunchCommand::Quit) message = kQuitMessage;
      else if (command == LaunchCommand::Pin) message = kPinMessage;
      else if (command == LaunchCommand::PinManager) message = kPinManagerMessage;
      else if (command == LaunchCommand::Unpin) message = kUnpinMessage;
      // This process was started by the shell (desktop shortcut, jump list, Start menu), so it is
      // the one holding the foreground right. Handing that right to the running copy is what makes
      // the settings window come up in front instead of quietly behind everything.
      DWORD ownerPid = 0;
      GetWindowThreadProcessId(existing, &ownerPid);
      if (ownerPid != 0) AllowSetForegroundWindow(ownerPid);
      PostMessageW(existing, message, 0, 0);
    } else {
      // Nothing is listening: leave a note instead of failing silently.
      OutputDebugStringW(L"TaskTile: the running copy could not be reached.\n");
    }
    return 0;
  }

  std::wstring error;
  if (!store_.Init(&error)) {
    MessageBoxW(nullptr, error.c_str(), L"TaskTile", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
  }

  settings_ = store_.LoadSettings();
  SettingsSanitize(settings_);
  Theme::Instance().ApplySettings(settings_);
  icons_.Configure(settings_.iconCacheEnabled, settings_.maxIconCacheSize);

  std::vector<std::wstring> warnings;
  apps_ = store_.LoadApps(&warnings);
  for (const auto& warning : warnings) store_.Log(L"apps.json: " + warning);
  RepairShortcutNames();
  ClampAppPagesToScreens();

  if (!CreateMessageWindow()) {
    MessageBoxW(nullptr, L"TaskTile could not create its message window.",
                L"TaskTile", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
  }

  // Restore / repair the startup registration for this (possibly moved) folder.
  if (settings_.startWithWindows) {
    const std::wstring exePath = ExePath().wstring();
    if (!StartupRegistrar::PointsTo(exePath)) {
      std::wstring startupError;
      if (!StartupRegistrar::Enable(exePath, &startupError)) {
        store_.Log(L"Startup registration failed: " + startupError);
      } else {
        store_.Log(L"Startup registration repaired for " + exePath);
      }
    }
  }

  Menus::EnableDarkModeIfPossible();
  Gfx::Init();  // load the embedded MiSans faces before the first paint
  store_.Log(L"Typeface: " + Gfx::FontStatus());
  store_.Log(L"Data folder: " + store_.DataDir().wstring() +
             L" (settings: " + store_.SettingsFile().wstring() + L")");
  EnsureTaskbarPresence();
  UpdateTaskbarButton();
  // The overlay needs the taskbar button to exist, which is what UpdateTaskbarButton() just made
  // sure of. If the shell has not published the button yet the follow timer will place it later.
  CreateIconOverlay();
  SetTimer(messageWindow_, kOverlayFollowTimerId, kOverlayFollowIntervalMs, nullptr);
  UpdateGlobalHotkey();

  tile_.Create(instance_,
               TileWindow::Callbacks{
                   [this] { ToggleLauncher(); },
                   [this](POINT pt) { ShowTileMenu(pt); },
                   [this](std::vector<std::wstring> paths) { AddDroppedFiles(std::move(paths)); },
                   [this] {
                     if (!launcher_.IsOpen()) OpenLauncher();
                   },
                   [this] { Reposition(); }});

  launcher_.Create(instance_,
                   LauncherWindow::Callbacks{
                       [this](size_t index) { ActivateItem(index); },
                       [this](size_t from, size_t to) {
                         const int a = GlobalIndex(from);
                         const int b = GlobalIndex(to);
                         if (a < 0 || b < 0) return;
                         if (!apps_.MoveIndex(static_cast<size_t>(a), static_cast<size_t>(b))) return;
                         std::wstring error;
                         if (!store_.SaveApps(apps_, &error)) {
                           store_.Log(L"apps.json save failed: " + error);
                         }
                         RefreshLauncherItems();
                       },
                       [this](size_t index, POINT pt) { ShowItemMenu(index, pt); },
                       [this](POINT pt) { ShowLauncherMenu(pt); },
                       [this](std::vector<std::wstring> paths) {
                         AddDroppedFiles(std::move(paths));
                       },
                       [this](int page) {
                         // The pager moved to another screen: remember which one, so closing and
                         // reopening the shutter comes back here, then hand over that screen's list.
                         settings_.launcherPage = page;
                         settingsDirty_ = true;
                         SetTimer(messageWindow_, kSaveSettingsTimerId, kSaveSettingsDelayMs, nullptr);
                         RefreshLauncherItems();
                         store_.Log(L"Screens: now on screen " + std::to_wstring(page + 1) + L".");
                       },
                       [this] {
                         if (previousForeground_ == nullptr || !IsWindow(previousForeground_) ||
                             previousForeground_ == tile_.Hwnd()) {
                           return;
                         }
                         // Only take the foreground back while we still have it. After an outside
                         // click the foreground already went where the user clicked; asking for it
                         // from the background is a request Windows denies by flashing our taskbar
                         // button, which looks like a notification.
                         const HWND foreground = GetForegroundWindow();
                         DWORD owner = 0;
                         if (foreground != nullptr) GetWindowThreadProcessId(foreground, &owner);
                         const bool weStillOwnIt = owner == GetCurrentProcessId();
                         store_.Log(std::wstring(L"Shutter closed: focus handed back: ") +
                                    (weStillOwnIt ? L"yes" : L"no (foreground is elsewhere)"));
                         if (weStillOwnIt) {
                           LogForeground(L"shutter closed (previous window)",
                                         SetForegroundWindow(previousForeground_));
                         }
                       },
                       [this] {
                         // DPI or display change: keep the panel on its icon instead of sending it
                         // back to the monitor's fallback corner.
                         if (!launcher_.IsOpen()) return;
                         if (settings_.showFloatingTile) {
                           launcher_.ShowPanel(monitor_, false);
                         } else {
                           launcher_.RelayoutNow();
                         }
                       }});
  launcher_.SetIconStore(&icons_);
  launcher_.WarmIcons();
  launcher_.SetLogger([this](const std::wstring& line) { store_.Log(line); });
  store_.Log(launcher_.AcceptsDrops() ? L"Shutter: OLE drop target registered."
                                      : L"Shutter: OLE drop target is unavailable; only the "
                                        L"shell's WM_DROPFILES fallback remains.");

  if (!settingsWindow_.Create(instance_)) {
    store_.Log(L"Settings window could not be created.");
  }
  launcher_.onActionsReordered = [this](const int order[4]) {
    static const wchar_t* kNames[] = {L"Add", L"Refresh", L"Settings", L"Exit"};
    std::wstring text;
    for (int i = 0; i < 4; ++i) {
      if (i > 0) text += L",";
      text += kNames[order[i]];
    }
    settings_.launcherActionsOrder = text;
    settingsDirty_ = true;
    SetTimer(messageWindow_, kSaveSettingsTimerId, kSaveSettingsDelayMs, nullptr);
    store_.Log(L"Shutter: command order is now " + text);
  };

  launcher_.onPageReorder = [this](int from, int to) {
    if (!apps_.MovePage(from, to)) {
      store_.Log(L"Screens: nothing to move from screen " + std::to_wstring(from + 1) + L" to " +
                 std::to_wstring(to + 1) + L".");
      return;
    }
    std::wstring error;
    if (!store_.SaveApps(apps_, &error)) {
      store_.Log(L"apps.json save failed: " + error);
    }
    // The page stays on its slot and simply holds what slid into it, so the list on show must be
    // rebuilt from the new order.
    RefreshLauncherItems();
    std::wstring order;
    for (const AppEntry& entry : apps_.Items()) {
      if (!order.empty()) order += L", ";
      order += entry.name + L"@" + std::to_wstring(entry.page + 1);
    }
    store_.Log(L"Screens: screen " + std::to_wstring(from + 1) + L" moved to " +
               std::to_wstring(to + 1) + L", page " +
               std::to_wstring(launcher_.Page() + 1) + L" now shows " +
               std::to_wstring(pageIds_.size()) + L" row(s); " + order);
  };

  launcher_.onPagePreview = [this](int from, int to) {
    // While the bead travels, the shutter shows what this page would hold after the drop.
    RefreshLauncherItemsWith(from, to);
    std::wstring rows;
    for (const std::wstring& id : pageIds_) {
      if (!rows.empty()) rows += L", ";
      const AppEntry* entry = apps_.Find(id);
      rows += entry != nullptr ? entry->name : id;
    }
    store_.Log(L"Screens: preview slot " + std::to_wstring(from + 1) + L" <- move " +
               std::to_wstring(to + 1) + L", page " + std::to_wstring(launcher_.Page() + 1) +
               L" shows [" + rows + L"].");
  };

  launcher_.onActionChoice = [this](int index) {
    switch (index) {
      case 1:
        RefreshIcons();
        break;
      case 2:
        store_.Log(L"Strip: settings chosen.");
        ShowSettingsWindow();
        break;
      case 3:
        Exit();
        break;
      default:
        break;
    }
  };

  // The add sheet that drops up from the "+" cell: the chosen row carries out the add.
  launcher_.onAddChoice = [this](int choice) {
    std::vector<std::wstring> paths;
    if (choice == 0) {
      // One more bead: the screens live in the settings, so the new screen is added by committing
      // a settings copy with the count raised - the same road the settings window takes.
      Settings next = settings_;
      const int screens = std::max(1, std::clamp(next.launcherPageCount, 1, 9));
      if (screens >= 9) {
        store_.Log(L"Screens: add bead ignored, nine screens already.");
        return;
      }
      next.launcherPageCount = screens + 1;
      SettingsSanitize(next);
      ApplySettings(next, true);
      settingsWindow_.SyncFromSettings(settings_);
      if (launcher_.IsOpen()) {
        launcher_.RelayoutNow();         // the bead strip appears with the second screen
        launcher_.GoToPage(screens);     // and the shutter turns to the new, empty screen
      }
      store_.Log(L"Screens: screen " + std::to_wstring(screens + 1) +
                 L" added from the shutter.");
    } else if (choice == 1) {
      if (dialogs::PickFolderPaths(launcher_.Hwnd(), &paths)) {
        AddDroppedFiles(std::move(paths));
      }
    } else if (choice == 2) {
      if (dialogs::PickApplicationFiles(launcher_.Hwnd(), &paths)) {
        AddDroppedFiles(std::move(paths));
      }
    }
  };

  launcher_.onRemoveItem = [this](size_t index) {
    // The glass minus in the shutter asked for this row to go: the same path as removing a row from
    // the Applications page, so the list on disk, the shutter and the settings page stay in step.
    const int global = GlobalIndex(index);
    if (global < 0) return;
    const AppEntry entry = apps_.Items()[static_cast<size_t>(global)];
    if (!apps_.Remove(entry.id)) return;
    std::wstring error;
    if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
    store_.Log(L"Shutter: removed \"" + entry.name + L"\" from the list.");
    RefreshLauncherItems();
    if (settingsWindow_.IsVisible()) settingsWindow_.ReloadApps();
  };

  // The outside-click hook must not treat a click on our own icon as "clicked elsewhere".
  launcher_.isOwnButtonPoint = [this](POINT pt) {
    if (overlayWindow_ == nullptr) return false;
    RECT rect{};
    if (!GetWindowRect(overlayWindow_, &rect)) return false;
    return PtInRect(&rect, pt) != FALSE;
  };

  settingsWindow_.SetCallbacks(SettingsWindow::Callbacks{
      [this](const Settings& next) { ApplySettings(next, true); },
      [this](const Settings& next) { ApplySettings(next, false); },
      [this] {
        ShellExecuteW(nullptr, L"open", store_.DataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      },
      [this] {
        Settings defaults = SettingsDefaults();
        ApplySettings(defaults, true);
        settingsWindow_.SyncFromSettings(settings_);
      },
      [this] { Reposition(); },
      [this] { Exit(); },
      [this] { ClearIconCache(); },
      [this] { return StatsText(); },
      [this] {
        // The settings window reports a deactivate even when the focus went to the preview shutter
        // the user just clicked, and at that moment the incoming window is not known yet. Settle it
        // a beat later: closing here would dismiss the preview under the pointer.
        if (settingsWindow_.IsVisible()) {
          SetTimer(messageWindow_, kPreviewFocusTimerId, 90, nullptr);
          return;
        }
        FinishPreview();
      },
      [this] { BeginSettingsPreview(); },
      [this] {
        std::vector<std::wstring> names;
        names.reserve(apps_.Size());
        for (const AppEntry& entry : apps_.Items()) names.push_back(entry.name);
        return names;
      },
      [this](int page) {
        ShowAddDialog(page);
        settingsWindow_.ReloadApps();
      },
      [this](int index, int page) {
        const int size = static_cast<int>(apps_.Size());
        const int screens = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));
        if (index < 0 || index >= size) return;
        AppEntry& slot = apps_.Items()[static_cast<size_t>(index)];
        const int target = std::clamp(page, 0, screens - 1);
        if (slot.page == target) return;
        slot.page = target;
        const std::wstring name = slot.name;
        std::wstring error;
        if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
        store_.Log(L"Applications: \"" + name + L"\" moved to screen " +
                   std::to_wstring(target + 1) + L".");
        RefreshLauncherItems();
      },
      [this] { return std::max(1, std::clamp(settings_.launcherPageCount, 1, 9)); },
      [this](int index, int delta) {
        const int size = static_cast<int>(apps_.Size());
        const int target = index + delta;
        if (index < 0 || index >= size || target < 0 || target >= size) return;
        if (!apps_.MoveIndex(static_cast<size_t>(index), static_cast<size_t>(target))) return;
        std::wstring error;
        if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
        RefreshLauncherItems();
      },
      [this](int index) {
        if (index < 0 || index >= static_cast<int>(apps_.Size())) return;
        const std::wstring id = apps_.Items()[static_cast<size_t>(index)].id;
        if (!apps_.Remove(id)) return;
        std::wstring error;
        if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
        RefreshLauncherItems();
      },
      [this] { settingsWindow_.ReloadApps(); },
      [this](std::vector<std::wstring> paths, int page) { AddDroppedFiles(std::move(paths), page); },
      [this](int from, int to) {
        if (!apps_.MoveIndex(static_cast<size_t>(from), static_cast<size_t>(to))) return;
        std::wstring error;
        if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
        RefreshLauncherItems();
      },
      [this](std::wstring* detail) {
        // Windows only accepts the pin request from the foreground app, and the settings window is
        // the foreground window of this process - so the request runs here, not in a helper.
        if (PinViaManagerInProcess(detail)) return true;
        // TaskbarManager declined; fall back to Windows' own menu, driven from a helper process so
        // our overlay is not in the way.
        if (overlayWindow_ != nullptr) ShowWindow(overlayWindow_, SW_HIDE);
        const bool viaMenu = RunPinHelper(detail);
        if (overlayWindow_ != nullptr) {
          ShowWindow(overlayWindow_, SW_SHOWNOACTIVATE);
          RepositionIconOverlay();
        }
        return viaMenu;
      },
      [this] { return PickCustomFontFile(); },
      [this] { return AddedFonts(); },
      [this](const std::wstring& family) { RemoveAddedFont(family); },
      [this]() {
        std::vector<SettingsWindow::Callbacks::ManageEntry> list;
        list.reserve(apps_.Size());
        for (const AppEntry& entry : apps_.Items()) {
          SettingsWindow::Callbacks::ManageEntry row;
          row.name = entry.name;
          row.iconPath = entry.EffectiveIconPath();
          row.iconIndex = entry.iconIndex;
          row.page = std::max(0, entry.page);
          list.push_back(std::move(row));
        }
        return list;
      },
      [this] {
        // Preview an animation style: the shutter has to be on screen for the animation to be seen,
        // so open it (passively) first and then replay the opening with the new style.
        launcher_.SetStyle(settings_, monitor_.Dpi());
        if (!launcher_.IsOpen()) {
          BeginSettingsPreview();
          if (!launcher_.IsOpen()) return;   // the preview never opened; nothing to animate
        }
        launcher_.PreviewOpenAnimation();
      },
      [this](int page) {
        // Folders join the list on the Applications page; the shutter opens them in Explorer.
        std::vector<std::wstring> folders;
        if (dialogs::PickFolderPaths(settingsWindow_.Hwnd(), &folders)) {
          AddDroppedFiles(std::move(folders), page);
        }
        settingsWindow_.ReloadApps();
      },
      [this] {
        // The screen count itself is the settings window's draft; here only the news is logged, the
        // count arrives through the commit that follows the click.
        store_.Log(L"Screens: screen " +
                   std::to_wstring(std::clamp(settings_.launcherPageCount, 1, 9) + 1) +
                   L" added from the Applications page.");
      },
      [this](int screen) {
        // Removing a screen folds its entries into the screen before it - or, for the first screen,
        // into the one that moves up - and pulls every later screen down one.
        const int screens = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));
        if (screen < 0 || screen >= screens || screens <= 1) return;
        bool changed = false;
        for (AppEntry& entry : apps_.Items()) {
          const int page = entry.page;
          int next = page;
          if (screen == 0) {
            next = std::max(0, page - 1);
          } else if (page == screen) {
            next = screen - 1;
          } else if (page > screen) {
            next = page - 1;
          }
          if (next != entry.page) {
            entry.page = next;
            changed = true;
          }
        }
        std::wstring error;
        if (changed && !store_.SaveApps(apps_, &error)) {
          store_.Log(L"apps.json save failed: " + error);
        }
        RefreshLauncherItems();
        store_.Log(L"Screens: screen " + std::to_wstring(screen + 1) +
                   L" removed from the Applications page; its entries moved to screen " +
                   std::to_wstring(screen > 0 ? screen : 1) + L".");
      },
      [this](int from, int to) {
        // Dragging a screen row moves that screen's entries with it, and the screens in between
        // shift one place the other way - the same arithmetic as moving a bead on the pager.
        const int screens = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));
        if (from < 0 || to < 0 || from == to || from >= screens || to >= screens) return;
        bool changed = false;
        for (AppEntry& entry : apps_.Items()) {
          int next = entry.page;
          if (next == from) {
            next = to;
          } else if (from < to && next > from && next <= to) {
            next -= 1;
          } else if (from > to && next >= to && next < from) {
            next += 1;
          }
          next = std::clamp(next, 0, screens - 1);
          if (next != entry.page) {
            entry.page = next;
            changed = true;
          }
        }
        std::wstring error;
        if (changed && !store_.SaveApps(apps_, &error)) {
          store_.Log(L"apps.json save failed: " + error);
        }
        RefreshLauncherItems();
        store_.Log(L"Screens: screen " + std::to_wstring(from + 1) + L" moved to " +
                   std::to_wstring(to + 1) + L" from the Applications page.");
      }});
  settingsWindow_.SetIconStore(&icons_);
  settingsWindow_.SetLogger([this](const std::wstring& line) { store_.Log(line); });
  SetTaskbarButtonLogger([this](const std::wstring& line) { store_.Log(line); });

  RegisterCustomFonts();
  Reposition();
  RefreshLauncherItems();
  RequestBrokenFlagsRefresh();  // warms the "is it installed?" cache before the first click
  // Warm the panel's text path too: the very first open used to spend ~150 ms loading the fonts and
  // measuring the list, which is long enough for the second click to arrive and close it again.
  monitor_.Refresh(messageWindow_, settings_);
  launcher_.WarmUp(settings_, monitor_.Dpi());
  if (settings_.showFloatingTile && !fullscreen_) {
    tile_.Show();
    tile_.Repaint();
  }

  fullscreenWatcher_.Start([this](bool fullscreen) {
    if (fullscreen_ == fullscreen) return;
    fullscreen_ = fullscreen;
    if (fullscreen) userOpenedShutter_ = false;  // a new full-screen app starts clean
    UpdateTileVisibility();
  });
  fullscreen_ = FullscreenWatcher::IsFullscreenForeground();
  UpdateTileVisibility();

  // A click on the pinned taskbar icon arrives as a launch; --startup (Run key) stays silent.
  switch (command) {
    case LaunchCommand::Show:
      OpenLauncherAtPoint(CursorPosition());
      if (const wchar_t* line = GetCommandLineW()) {
        const std::wstring text = line;
        const std::wstring key = L"--test-pager=";
        const size_t at = text.find(key);
        if (at != std::wstring::npos) {
          // A real click on the page indicator, so the shot shows what the user would see.
          const int page = _wtoi(text.c_str() + at + key.size());
          const bool moved = launcher_.DebugClickPage(page);
          store_.Log(launcher_.DebugPagerReport());
          store_.Log(L"Pager: click on page " + std::to_wstring(page + 1) + L" -> " +
                     (moved ? L"switched" : L"stayed") + L", pages " +
                     std::to_wstring(launcher_.PageCount()));
        }
        if (const size_t swAt = text.find(L"--test-page-switch=");
            swAt != std::wstring::npos) {
          // Switch screens and freeze the switch part-way so the shot catches it in flight.
          const wchar_t* arg = text.c_str() + swAt + wcslen(L"--test-page-switch=");
          const int page = _wtoi(arg);
          const wchar_t* comma = wcschr(arg, L',');
          const int hold = comma != nullptr ? _wtoi(comma + 1) : -1;
          const bool moved = launcher_.DebugPageGoto(page, hold);
          store_.Log(L"Screens: test switch to page " + std::to_wstring(page) + L" -> " +
                     (moved ? L"started" : L"stayed") + L", now " +
                     std::to_wstring(launcher_.Page() + 1) + L".");
        }
        if (const size_t rmAt = text.find(L"--test-remove-at=");
            rmAt != std::wstring::npos) {
          // Wheel to the foot of the list, remove a row there and read the scroll back: the view
          // has to stay where it was instead of snapping to the first row.
          const int index = _wtoi(text.c_str() + rmAt + wcslen(L"--test-remove-at="));
          launcher_.DebugWheel(-60);
          launcher_.DebugWheel(0);
          RemoveItem(static_cast<size_t>(std::max(0, index)));
          launcher_.DebugWheel(0);
        }
        if (const size_t beadsAt = text.find(L"--test-beads");
            beadsAt != std::wstring::npos) {
          // Walk the beads from left to right and log which screen each click lands on.
          const int pages = launcher_.PageCount();
          std::wstring hits;
          for (int i = 0; i < pages; ++i) {
            launcher_.DebugClickPage(i);
            const int now = launcher_.Page();
            hits += (now == i) ? L'1' : L'0';
            store_.Log(L"Beads: clicked bead " + std::to_wstring(i + 1) + L" -> screen " +
                       std::to_wstring(now + 1) + L".");
          }
          store_.Log(L"Beads: " + std::to_wstring(pages) + L" beads, hits " + hits + L".");
        }
        if (const size_t dragAt = text.find(L"--test-bead-drag=");
            dragAt != std::wstring::npos) {
          // Press a bead, pull it onto another slot and let go: screens change places.
          const wchar_t* arg = text.c_str() + dragAt + wcslen(L"--test-bead-drag=");
          const int from = _wtoi(arg) - 1;
          const wchar_t* comma = wcschr(arg, L',');
          const int to = comma != nullptr ? _wtoi(comma + 1) - 1 : from;
          const bool landed = launcher_.DebugBeadDrag(from, to);
          std::wstring order;
          for (const AppEntry& entry : apps_.Items()) {
            if (!order.empty()) order += L", ";
            order += entry.name + L"@" + std::to_wstring(entry.page + 1);
          }
          store_.Log(L"Screens: bead drag " + std::wstring(landed ? L"landed" : L"MISSED") +
                     L" on slot " + std::to_wstring(launcher_.Page() + 1) + L"; " + order);
        }
        if (const size_t stripAt = text.find(L"--test-strip-add=");
            stripAt != std::wstring::npos) {
          const int cell = _wtoi(text.c_str() + stripAt + wcslen(L"--test-strip-add="));
          store_.Log(L"Strip: test posts a click on cell " + std::to_wstring(cell) + L".");
          launcher_.DebugPostActionClick(cell);
        }
        if (const size_t sheetAt = text.find(L"--test-add-sheet=");
            sheetAt != std::wstring::npos) {
          // Open the sheet from the "+" and pick a row: the whole path, from press to add.
          const int item = _wtoi(text.c_str() + sheetAt + wcslen(L"--test-add-sheet="));
          const bool picked = launcher_.DebugAddSheetPick(item, true);
          store_.Log(L"Strip: add sheet row " + std::to_wstring(item) +
                     (picked ? L" picked." : L" NOT picked (the sheet did not open)."));
        }
        if (const size_t wheelAt = text.find(L"--test-wheel=");
            wheelAt != std::wstring::npos) {
          // Real wheel notches straight into the window: the screen must stay, only rows scroll.
          const int notches = _wtoi(text.c_str() + wheelAt + 13);
          launcher_.DebugClickPage(0);
          const bool stayed = launcher_.DebugWheel(notches == 0 ? -3 : notches);
          store_.Log(L"Wheel: screens " + std::wstring(stayed ? L"unchanged" : L"CHANGED") +
                     L" after the wheel, now on page " + std::to_wstring(launcher_.Page() + 1) +
                     L" of " + std::to_wstring(launcher_.PageCount()) + L".");
        }
        size_t wdAt = std::wstring::npos;
        size_t wdArg = 0;
        const wchar_t* wdFlags[] = {L"--test-wheel-drag=", L"--test-wheel-hold=",
                                    L"--test-wheel-still=", L"--test-wheel-still-hold="};
        for (const wchar_t* flag : wdFlags) {
          const size_t at = text.find(flag);
          if (at == std::wstring::npos) continue;
          wdAt = at;
          wdArg = at + wcslen(flag);
          break;
        }
        const bool still = text.find(L"--test-wheel-still") != std::wstring::npos;
        if (wdAt != std::wstring::npos) {
          // Press a row, lift it, walk it with the wheel and drop it: the wheel path must drive the
          // same drag state the mouse does.
          const int row = _wtoi(text.c_str() + wdArg);
          const wchar_t* comma = wcschr(text.c_str() + wdArg, L',');
          const int notches = comma != nullptr ? _wtoi(comma + 1) : 0;
          const bool hold = text.find(L"--test-wheel-hold=") != std::wstring::npos ||
                            text.find(L"--test-wheel-still-hold=") != std::wstring::npos;
          store_.Log(L"Test: " + launcher_.DebugWheelDrag(row, notches == 0 ? -2 : notches, !hold,
                                                        !still));
        }
        if (const size_t growAt = text.find(L"--test-page-grow=");
            growAt != std::wstring::npos) {
          launcher_.DebugClickPage(1);  // stand on the empty second screen
          launcher_.DebugPageGrow(_wtoi(text.c_str() + growAt + 16));
        }
        if (const size_t nearAt = text.find(L"--test-bead-offset=");
            nearAt != std::wstring::npos) {
          // The beads are tiny: click six pixels up and seven across from a bead's middle.
          const int target = _wtoi(text.c_str() + nearAt + 19);
          int dx = 7;
          int dy = -6;
          if (const size_t deltaAt = text.find(L"--test-bead-delta=");
              deltaAt != std::wstring::npos) {
            dx = _wtoi(text.c_str() + deltaAt + 18);
            const wchar_t* comma = wcschr(text.c_str() + deltaAt + 18, L',');
            if (comma != nullptr) dy = _wtoi(comma + 1);
          }
          const bool landed = launcher_.DebugClickPageOffset(target, dx, dy);
          store_.Log(L"Pager: near-miss click " + std::wstring(landed ? L"switched" : L"missed") +
                     L" to page " + std::to_wstring(launcher_.Page() + 1) + L" of " +
                     std::to_wstring(launcher_.PageCount()) + L".");
        }
      }
      break;
    case LaunchCommand::Add:
      ShowAddDialog();
      break;
    case LaunchCommand::Settings:
      if (const wchar_t* line = GetCommandLineW()) {
        const std::wstring text = line;
        if (text.find(L"--test-custom-font") != std::wstring::npos) testCustomFont_ = true;
        if (text.find(L"--test-add-font") != std::wstring::npos) {
          testAddFont_ = true;
          openSettingsPage_ = 2;
        }
        if (text.find(L"--test-pager-grid") != std::wstring::npos) {
          testPagerGrid_ = true;
          openSettingsPage_ = 8;   // the design grid lives on its own page
        }
      }
      ShowSettingsWindow();
      break;
    case LaunchCommand::SettingsPage: {
      openSettingsPage_ = 6;   // Applications, unless --settings-page=N said otherwise
      if (const wchar_t* line = GetCommandLineW()) {
        const std::wstring text = line;
        const std::wstring key = L"--test-font-select=";
        const size_t at = text.find(key);
        if (at != std::wstring::npos) {
          openSettingsPage_ = 2;
          testFontSelect_ = std::stoi(text.substr(at + key.size()));
        }
      }
      if (const wchar_t* line = GetCommandLineW()) {
        const std::wstring text = line;
        if (text.find(L"--test-add-font") != std::wstring::npos) {
          openSettingsPage_ = 2;
          testAddFont_ = true;
        }
      }
      if (const wchar_t* line = GetCommandLineW()) {
        const std::wstring text = line;
        bool testMode = false;
        if (text.find(L"--test-flyout") != std::wstring::npos) {
          openSettingsPage_ = 2;
          openPickerForTest_ = 0;
          testMode = true;
        }
        if (text.find(L"--test-scrollbar-custom") != std::wstring::npos) {
          openSettingsPage_ = 2;
          testBarCustom_ = true;
          testMode = true;
        }
        if (text.find(L"--test-chip-swap") != std::wstring::npos) {
          openSettingsPage_ = 6;
          testChipSwap_ = true;
          testMode = true;
        }
        const std::wstring fontKey = L"--test-font-select=";
        const size_t fontAt = text.find(fontKey);
        if (fontAt != std::wstring::npos) {
          testFontSelect_ = _wtoi(text.c_str() + fontAt + fontKey.size());
          openSettingsPage_ = 2;
          testMode = true;
        }
        if (text.find(L"--test-live-colour") != std::wstring::npos) {
          openSettingsPage_ = 2;
          testLiveColour_ = true;
          testMode = true;
        }
        const std::wstring testKey = L"--test-colours=";
        const size_t testAt = text.find(testKey);
        if (testAt != std::wstring::npos) {
          testColourRounds_ = std::max(1, _wtoi(text.c_str() + testAt + testKey.size()));
          openSettingsPage_ = 2;   // the colour pickers live on Appearance
          testMode = true;
        }
        if (text.find(L"--test-pager-grid") != std::wstring::npos) {
          openSettingsPage_ = 8;
          testPagerGrid_ = true;
          testMode = true;
        }
        if (text.find(L"--test-bead-colour") != std::wstring::npos) {
          openSettingsPage_ = 7;
          testBeadColour_ = true;
          testMode = true;
        }
        const std::wstring key = L"--settings-page=";
        const size_t at = text.find(key);
        if (at != std::wstring::npos) {
          const int page = std::clamp(_wtoi(text.c_str() + at + key.size()), 0, 8);
          if (!testMode) openSettingsPage_ = page;
        }
      }
      if (const wchar_t* line = GetCommandLineW()) {
        if (std::wstring(line).find(L"--test-custom-font") != std::wstring::npos) {
          testCustomFont_ = true;
        }
      }
      ShowSettingsWindow();
      break;
    }
    case LaunchCommand::Pin: {
      std::wstring detail;
      const bool pinnedNow = PinTaskbar(&detail);
      store_.Log(std::wstring(L"Taskbar pin: ") + (pinnedNow ? L"pinned" : L"not pinned") +
                 L" - " + detail);
      break;
    }

    case LaunchCommand::Quit:
      Exit();
      break;
    case LaunchCommand::Startup:
      break;
  }

  if (!warnings.empty()) {
    dialogs::ShowInfo(nullptr, L"TaskTile",
                      L"Some launcher entries could not be read:\n\n" + Join(warnings, L"\n"));
  }
  if (!store_.LastLoadWarning().empty()) {
    dialogs::ShowInfo(nullptr, L"TaskTile", store_.LastLoadWarning());
    store_.ClearLoadWarning();
  }

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (msg.message == WM_INPUT) {
      // MSG.pt is where the pointer was when the input was posted. Reading GetCursorPos() later, in
      // the window procedure, is what made a click on the icon look like a click somewhere else:
      // the user had already moved the mouse on by the time the press was handled.
      rawMsgPoint_ = msg.pt;
      rawMsgPointValid_ = true;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  Shutdown();
  return 0;
}

bool Application::CreateMessageWindow() {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = MessageWndProc;
  wc.hInstance = instance_;
  wc.lpszClassName = kMessageClass;
  if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

  messageWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW, kMessageClass, L"TaskTile", WS_POPUP, 0, 0, 0,
                                   0, nullptr, nullptr, instance_, this);
  if (messageWindow_ == nullptr) return false;
  SyncAccentDrift();   // a saved Rotate mode starts drifting as soon as the timer target exists

  taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");

  // Clicks on the task button are delivered here as raw mouse input: the shell notifies the window
  // only when it activates it, which never happens while TaskTile is already the foreground app.
  RAWINPUTDEVICE device{};
  device.usUsagePage = 0x01;  // generic desktop
  device.usUsage = 0x02;      // mouse
  device.dwFlags = RIDEV_INPUTSINK;
  device.hwndTarget = messageWindow_;
  rawInputRegistered_ = RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;
  store_.Log(rawInputRegistered_ ? L"Taskbar button: watching for clicks on the button."
                                 : L"Taskbar button: raw mouse input is unavailable.");
  return true;
}

LRESULT CALLBACK Application::HostWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  Application* self = nullptr;
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
    self = static_cast<Application*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  } else {
    self = reinterpret_cast<Application*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }

  switch (message) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      // The window is one pixel of nothing: validate the update region so Windows stops asking.
      PAINTSTRUCT paint{};
      BeginPaint(hwnd, &paint);
      EndPaint(hwnd, &paint);
      return 0;
    }
    case WM_ACTIVATE:
      if (LOWORD(wParam) == WA_ACTIVE || LOWORD(wParam) == WA_CLICKACTIVE) {
        if (self != nullptr) self->OnHostActivated();
      }
      return 0;
    case WM_SIZE:
      if (self == nullptr) break;
      if (wParam == SIZE_MINIMIZED) {
        // Explorer minimises the window behind a taskbar button when the user clicks that button
        // while the app is in front. The host is invisible, so honouring the minimise keeps the
        // shell's own bookkeeping intact - and the request itself is the click we care about.
        self->hostMinimized_ = true;
        self->OnHostActivated();
        return 0;
      }
      if (wParam == SIZE_RESTORED && self->hostMinimized_) {
        // Clicking the button of a minimised app restores it: that click shows the shutter again.
        self->hostMinimized_ = false;
        self->OnHostActivated();
      }
      break;
    case WM_CLOSE:
      // Closing through the thumbnail or Alt+F4 must not take the taskbar button away.
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool Application::CreateTaskbarHostWindow() {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = HostWndProc;
  wc.hInstance = instance_;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(1));
  wc.hIconSm = wc.hIcon;
  wc.lpszClassName = kHostClass;
  if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    store_.Log(L"Taskbar button: window class registration failed.");
    return false;
  }

  // An empty title keeps the shell's hover tooltip down to the bare icon.
  hostWindow_ = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_LAYERED, kHostClass, L"", WS_POPUP,
                                kHostParkX, kHostParkX, kHostSize, kHostSize, nullptr, nullptr,
                                instance_, this);
  if (hostWindow_ == nullptr) {
    store_.Log(L"Taskbar button: window creation failed (" +
               std::to_wstring(GetLastError()) + L").");
    return false;
  }
  // An almost fully transparent layered window stays a real, clickable taskbar entry.
  SetLayeredWindowAttributes(hostWindow_, 0, 1, LWA_ALPHA);
  // Nothing sensible can be previewed for an invisible window, so ask the shell to show the icon
  // instead of a live thumbnail, and to keep Aero Peek out of the way: the button is a switch,
  // not a window the user can peek at.
  // A cloaked window is one the compositor never draws, and the shell's hover preview has nothing
  // to show for it: no thumbnail, no placeholder, no tooltip. The taskbar button stays, because it
  // exists in the shell's list rather than in the compositor's.
  const BOOL cloak = TRUE;
  DwmSetWindowAttribute(hostWindow_, DWMWA_CLOAK, &cloak, sizeof(cloak));
  const BOOL iconic = TRUE;
  DwmSetWindowAttribute(hostWindow_, DWMWA_FORCE_ICONIC_REPRESENTATION, &iconic, sizeof(iconic));
  // The shell's hover preview falls back to the window icon for a window it cannot render; without
  // one it draws a generic picture placeholder, which is what made the button look broken.
  const HICON iconBig = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                     GetSystemMetrics(SM_CXICON),
                                                     GetSystemMetrics(SM_CYICON), 0));
  const HICON iconSmall = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                       GetSystemMetrics(SM_CXSMICON),
                                                       GetSystemMetrics(SM_CYSMICON), 0));
  if (iconBig != nullptr) {
    SendMessageW(hostWindow_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig));
  }
  if (iconSmall != nullptr) {
    SendMessageW(hostWindow_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall));
  }
  const BOOL disallowPeek = TRUE;
  DwmSetWindowAttribute(hostWindow_, DWMWA_DISALLOW_PEEK, &disallowPeek, sizeof(disallowPeek));
  const BOOL excludeFromPeek = TRUE;
  DwmSetWindowAttribute(hostWindow_, DWMWA_EXCLUDED_FROM_PEEK, &excludeFromPeek,
                        sizeof(excludeFromPeek));
  // The hover preview the shell draws for a task button is labelled with the window title; the
  // button is a switch, not a document, so it carries no label at all.
  ITaskbarList3* taskbarList = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&taskbarList))) &&
      taskbarList != nullptr) {
    if (SUCCEEDED(taskbarList->HrInit())) taskbarList->SetThumbnailTooltip(hostWindow_, L"");
    taskbarList->Release();
  }
  // The panel keeps this window in the foreground while it is open, so a click on the taskbar
  // button always reaches it as either an activation or a minimise of one and the same window.
  launcher_.SetFocusAnchor(hostWindow_);
  store_.Log(L"Taskbar button: parked off-screen, click opens the launcher.");
  return true;
}

void Application::UpdateTaskbarButton() {
  if (settings_.showTaskbarButton) {
    if (hostWindow_ == nullptr && !CreateTaskbarHostWindow()) return;
    ShowWindow(hostWindow_, SW_SHOWNOACTIVATE);
  } else if (hostWindow_ != nullptr) {
    ShowWindow(hostWindow_, SW_HIDE);
  }
}

void Application::LogForeground(const wchar_t* where, BOOL ok) {
  store_.Log(std::wstring(L"Foreground: ") + where + (ok != FALSE ? L" ok" : L" REFUSED"));
}

void Application::OnHostActivated() {
  if (shuttingDown_ || hostWindow_ == nullptr) return;
  // Explorer activated or minimised the invisible window behind the button. The click that did it
  // is handled in HandleRawMouse, so all that is left is to keep the shell's bookkeeping usable:
  // an iconified host would turn the next click into "restore" instead of "activate".
  if (IsIconic(hostWindow_)) {
    ShowWindow(hostWindow_, SW_SHOWNOACTIVATE);
    store_.Log(L"Taskbar button: restored the host window.");
  }
  hostMinimized_ = false;
}

void Application::HandleRawMouse(LPARAM lParam) {
  if (shuttingDown_) return;
  RAWINPUT input{};
  UINT size = sizeof(input);
  if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &input, &size,
                      sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
    return;
  }
  if (input.header.dwType != RIM_TYPEMOUSE) return;
  const USHORT flags = input.data.mouse.usButtonFlags;

  // A single raw packet can carry both transitions of a fast click (down *and* up). Handling only
  // the down half and returning left the app believing the button was still held, and the next
  // press - the user's next click - was then thrown away as a duplicate. That is exactly the "first
  // click does nothing, the second opens it" behaviour.
  const bool pressFlag = (flags & RI_MOUSE_LEFT_BUTTON_DOWN) != 0;
  const bool releaseFlag = (flags & RI_MOUSE_LEFT_BUTTON_UP) != 0;

  // A wheel notch while a row is held walks that row; the rest of the time the window message
  // handles scrolling exactly as before.
  if ((flags & RI_MOUSE_WHEEL) != 0) {
    const int delta = static_cast<short>(input.data.mouse.usButtonData);
    const bool moved = launcher_.IsOpen() && delta != 0 && launcher_.HandleDragWheel(delta);
    wchar_t line[128]{};
    swprintf_s(line, L"RAW wheel delta=%d open=%d movedRow=%d", delta,
               launcher_.IsOpen() ? 1 : 0, moved ? 1 : 0);
    store_.Log(line);
    if (moved) return;
  }

  // One line per click packet: the exact flags, position and message time. Without this the only
  // visible symptom was "nothing happened", and there was no way to tell whether the click never
  // arrived, arrived twice, or was rejected by one of the guards.
  if (pressFlag || releaseFlag) {
    const POINT at = rawMsgPointValid_ ? rawMsgPoint_ : CursorPosition();
    wchar_t line[192]{};
    swprintf_s(line, L"RAW flags=%04X at=%ld,%ld msgTime=%lu leftDown=%d panel=%d",
               static_cast<unsigned>(flags), at.x, at.y,
               static_cast<unsigned long>(GetMessageTime()), leftDown_ ? 1 : 0,
               launcher_.IsOpen() ? 1 : 0);
    store_.Log(line);
  }

  if (pressFlag) {
    const POINT point = rawMsgPointValid_ ? rawMsgPoint_ : CursorPosition();
    const ULONGLONG nowTick = GetTickCount64();
    // A "down" flag proves the button is down again, so a down state that survived a lost release
    // is stale: drop it instead of swallowing this press. The check is the physical key, not a
    // timer - a slow click must not look stale, and a lost release must not look like a new press.
    // Edge detection with no guessing: a DOWN only counts when the state says the button is up.
    // If a DOWN arrives while the state says "down", the release of that click was never delivered
    // (which is what a fast click produces here) - so it is a new press, not a duplicate.
    if (leftDown_) {
      store_.Log(L"Click: down without a release - the previous release was lost, treating it as a "
                 L"new press");
      leftDown_ = false;
    }
    // Only hardware that reports one press twice is filtered, and that happens within a few
    // milliseconds; anything slower is a second click by the user.
    if (nowTick - lastPressTick_ < kChatterPressMs) {
      store_.Log(std::wstring(L"Click: duplicated press ignored, ") +
                 std::to_wstring(nowTick - lastPressTick_) + L" ms after the previous one" +
                 (leftDown_ ? L" (button was still down)" : L""));
      if (releaseFlag) {
        leftDown_ = false;
        launcher_.SetGestureOnOwnButton(false);
        launcher_.SetPointerHeld(false);
      }
      return;
    }
    leftDown_ = true;
    lastPressTick_ = nowTick;
    ++pressCount_;
    // Remember only presses that start on the taskbar: everything else is somebody else's click.
    rawPressOnTaskbar_ = IsPointOverTaskbar(point);
    // A press on our own icon is the toggle, never the start of a drag towards the panel.
    // The overlay sits exactly on the icon and takes the hit itself, so this is the exact answer
    // and it costs nothing. Only when the taskbar got the click instead (the shell re-lays its
    // buttons whenever an app opens or closes, leaving the overlay behind) does the slow check run,
    // and then the overlay is nudged back into place.
    // A press inside the open shutter belongs to the shutter - a row click, a drag. The overlay
    // check below can be fooled (a re-laid taskbar, a stale button rectangle that happens to cover
    // the panel), and a false positive here closes the shutter under the pointer.
    bool onOwnPanel = false;
    if (launcher_.IsOpen() && launcher_.Hwnd() != nullptr) {
      RECT panel{};
      if (GetWindowRect(launcher_.Hwnd(), &panel) != FALSE && PtInRect(&panel, point)) {
        onOwnPanel = true;
      }
    }
    const bool overOverlayWindow = !onOwnPanel && WindowFromPoint(point) == overlayWindow_;
    bool onOwnButton = overOverlayWindow;
    if (!onOwnButton && !onOwnPanel && overlayWindow_ != nullptr) {
      // The overlay is parked exactly on the button, so its own rectangle is the cheapest and most
      // reliable answer. Falling back to the shell's rectangle first meant a click could be missed
      // whenever that rectangle was not cached yet.
      RECT overlay{};
      if (GetWindowRect(overlayWindow_, &overlay) != FALSE) {
        // A click on the taskbar makes the shell re-lay its buttons, which shifts our button by a
        // few pixels while the overlay is still where it was. Inside that slack the click is ours.
        const int pad = Scale(10, monitor_.Dpi());
        overlay.left -= pad;
        overlay.top -= pad;
        overlay.right += pad;
        overlay.bottom += pad;
        if (PtInRect(&overlay, point)) onOwnButton = true;
      }
    }
    if (!onOwnButton && !onOwnPanel && IsPointOverTaskbar(point)) {
      // ('near' and 'far' are legacy macros in windows.h, so the rectangle needs another name.)
      RECT buttonRect{};
      const bool haveRect = GetTaskbarButtonRectCached(&buttonRect, 8000);
      const int reach = Scale(80, monitor_.Dpi());
      int dx = haveRect ? buttonRect.left - point.x : 0;
      int dy = haveRect ? buttonRect.top - point.y : 0;
      if (dx < 0) dx = -dx;
      if (dy < 0) dy = -dy;
      const bool closeEnough = !haveRect || (dx < reach && dy < reach);
      if (closeEnough) {
        onOwnButton = IsPointOverOwnTaskbarButton(point, false);
        if (onOwnButton) RepositionIconOverlay();
        // A click on the taskbar is exactly when the shell may have re-laid the button: refresh the
        // rectangle in the background so the overlay follows before the next click.
        MaybeRefreshButtonRect(1500);
      }
    }
    store_.Log(L"Click: press " + std::to_wstring(point.x) + L"," + std::to_wstring(point.y) +
               L" ownPanel=" + std::to_wstring(onOwnPanel ? 1 : 0) +
               L" overlayWindow=" + std::to_wstring(overOverlayWindow ? 1 : 0) +
               L" ownButton=" + std::to_wstring(onOwnButton ? 1 : 0));
    if (onOwnPanel && !onOwnButton) {
      // The shutter is layered, so a press on transparent pixels never arrives as a window message:
      // the page strip is driven from here instead.
      if (launcher_.HandlePagerPress(point)) return;
    }
    rawDragWatch_ = !onOwnButton;
    rawHoverTick_ = 0;
    rawPressPoint_ = point;
    // Remember whether this press was aimed at our own button: the shell may forward the same click
    // to us again as an activation request, and that echo must not toggle a second time.
    lastPressOnOwnButton_ = onOwnButton;
    lastOwnPressTick_ = GetTickCount64();
    launcher_.SetGestureOnOwnButton(onOwnButton);
    launcher_.SetPointerHeld(true);
    if (!onOwnButton) SetTimer(messageWindow_, kDragWatchTimerId, kDragWatchIntervalMs, nullptr);
    if (onOwnButton) {
      // Act on the press: a shutter that waits for the button to come back up feels heavy even
      // when the animation itself is short.
      const ULONGLONG pressTick = GetTickCount64();
      ToggleFromTaskbarClick(point);
      store_.Log(L"Click: handled in " + std::to_wstring(GetTickCount64() - pressTick) + L" ms");
      rawToggledOnPress_ = true;
    }
    if (!releaseFlag) return;
  }

  if (releaseFlag) {
    leftDown_ = false;
    KillTimer(messageWindow_, kDragWatchTimerId);
    launcher_.SetGestureOnOwnButton(false);
    launcher_.SetPointerHeld(false);
    rawDragWatch_ = false;
    rawHoverTick_ = 0;
    // Only the press toggles. Handling the release as well (as a fallback) meant one physical
    // click could open and close the shutter in a single gesture.
    rawPressOnTaskbar_ = false;
    rawToggledOnPress_ = false;
    return;
  }

}

LRESULT CALLBACK Application::OverlayWndProc(HWND hwnd, UINT message, WPARAM wParam,
                                             LPARAM lParam) {
  Application* self = reinterpret_cast<Application*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
    self = static_cast<Application*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  switch (message) {
    case WM_NCHITTEST:
      return HTCLIENT;
    case WM_ERASEBKGND:
      return 1;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_SETCURSOR:
      // The overlay is a transparent hit-test surface: it has no cursor of its own to show, and
      // letting the default handling run is what lets a busy cursor appear over the icon.
      if (LOWORD(lParam) == HTCLIENT) {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_RBUTTONUP:
      if (self != nullptr) {
        self->store_.Log(L"Overlay: right click received.");
        self->ShowLauncherMenu(CursorPosition());
      }
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool Application::CreateIconOverlay() {
  if (overlayWindow_ != nullptr) return true;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = OverlayWndProc;
  wc.hInstance = instance_;
  wc.lpszClassName = L"TaskTile.IconOverlay";
  if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

  RECT rect{};
  if (!FindTaskbarButtonRect(L"TaskTile.Launcher", &rect)) return false;
  const int slack = 4;
  overlayWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
                                   L"TaskTile.IconOverlay", L"", WS_POPUP, rect.left - slack,
                                   rect.top - slack, rect.right - rect.left + slack * 2,
                                   rect.bottom - rect.top + slack * 2, nullptr, nullptr, instance_,
                                   this);
  if (overlayWindow_ == nullptr) return false;
  // One step above fully transparent: alpha 0 makes a layered window transparent to hit testing
  // too, and the shell's drag hit test would look straight through it.
  SetLayeredWindowAttributes(overlayWindow_, 0, 1, LWA_ALPHA);
  overlayTarget_ = DropTarget::Create(
      overlayWindow_,
      [this](std::vector<std::wstring> paths) {
        store_.Log(L"Drop: released on the taskbar button.");
        AddDroppedFiles(std::move(paths));
      },
      [this](bool hovering) { OnIconHover(hovering); });
  ShowWindow(overlayWindow_, SW_SHOWNOACTIVATE);
  store_.Log(L"Taskbar button: overlay parked over the icon at " + std::to_wstring(rect.left) +
             L"," + std::to_wstring(rect.top) + L" (drop target " +
             (overlayTarget_ != nullptr ? L"ok" : L"FAILED") + L").");
  return true;
}

void Application::RepositionIconOverlay() {
  if (overlayWindow_ == nullptr) return;
  RECT rect{};
  // No shell round trip here: this runs four times a second, and the taskbar rarely moves. The
  // rectangle is refreshed explicitly (start-up, display changes, or when the overlay looks
  // misplaced), never on this path: every UI Automation query makes the shell - which owns the
  // taskbar under our overlay - work, and a busy shell is what shows the thumbnail, the loading
  // cursor and a delayed first click.
  if (!GetTaskbarButtonRectCached(&rect, 8000)) return;
  const int slack = 4;
  const int left = rect.left - slack;
  const int top = rect.top - slack;
  const int width = rect.right - rect.left + slack * 2;
  const int height = rect.bottom - rect.top + slack * 2;
  // Only touch the window when it has to move or is not on top already. Re-raising it four times a
  // second made the shell (which owns the taskbar underneath) re-lay its own windows just as often,
  // and an explorer busy doing that is what puts the busy cursor over the icon.
  RECT current{};
  const bool haveCurrent = GetWindowRect(overlayWindow_, &current) != FALSE;
  const bool moved = !haveCurrent || current.left != left || current.top != top ||
                     current.right - current.left != width || current.bottom - current.top != height;
  // When it is already in place, only re-raise it if something actually got above it: moving the
  // window four times a second made the shell re-lay its own taskbar just as often, and explorer
  // busy doing that is what puts the busy cursor over the icon.
  if (!moved) {
    const POINT centre{left + width / 2, top + height / 2};
    if (WindowFromPoint(centre) == overlayWindow_) return;
  }
  SetWindowPos(overlayWindow_, HWND_TOPMOST, left, top, width, height,
               SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void Application::OnIconHover(bool hovering) {
  if (!hovering || launcher_.IsOpen() || shuttingDown_) return;
  POINT point{};
  if (!FindTaskbarButtonCenter(L"TaskTile.Launcher", &point)) point = CursorPosition();
  store_.Log(L"Drop: a dragged item is over the taskbar button, opening the shutter.");
  launcher_.SetPassiveOpen(true);
  OpenLauncherAtPoint(point);
}

void Application::ToggleFromTaskbarClick(POINT screenPoint) {
  const ULONGLONG now = GetTickCount64();

  // The settings window is open, so the icon click belongs to it and the shutter on screen is its
  // corner preview. Bring the settings window forward (restored if it was minimized) and leave the
  // preview alone: re-anchoring it over the icon here made it appear over the icon for an instant
  // and then jump back to the corner, because the settings activation that followed the click
  // ("Preview: mode on", 5 ms later in the log) re-attached preview mode and re-placed it.
  if (settingsWindow_.IsVisible()) {
    store_.Log(L"Taskbar button: the settings window is open, bringing it forward.");
    ForceSettingsForeground();
    if (!launcher_.IsOpen()) BeginSettingsPreview();   // restored: the preview rolls back out
    lastToggleTick_ = now;
    return;
  }

  // The settings preview is parked in the bottom-right corner. This click is the user asking for the
  // real shutter, so it is re-placed over its icon instead of being toggled shut or left in the
  // corner: the corner placement belongs to the settings window only.
  if (launcher_.IsOpen() && launcher_.IsCornerAnchored()) {
    store_.Log(L"Preview: off from the taskbar toggle (corner preview re-anchored).");
    launcher_.SetPreviewMode(false);
    OpenLauncherAtPoint(screenPoint);
    lastToggleTick_ = now;
    return;
  }

  if (now - lastToggleTick_ < kToggleCooldownMs) {
    store_.Log(L"Click: toggle swallowed, " + std::to_wstring(now - lastToggleTick_) +
               L" ms after the previous one");
    return;
  }
  lastToggleTick_ = now;
  // The corner placement belongs to the settings preview. A click on the icon must always bring the
  // shutter back over the icon, even if the preview left it parked in the corner.
  if (launcher_.IsOpen() && launcher_.IsCornerAnchored()) {
    store_.Log(L"Preview: off from the taskbar button (corner preview re-anchored).");
    launcher_.SetPreviewMode(false);
    store_.Log(L"Taskbar button: the preview was in the corner, re-anchoring over the icon.");
    OpenLauncherAtPoint(screenPoint);
    return;
  }
  store_.Log(launcher_.IsOpen() ? L"Taskbar button: closing the launcher."
                                : L"Taskbar button: opening the launcher.");
  ToggleLauncherAtPoint(screenPoint);
}

void Application::Shutdown() {
  shuttingDown_ = true;
  fullscreenWatcher_.Stop();
  FlushPendingSettings();  // a change made in the last 400 ms still lands on disk
  std::wstring error;
  store_.SaveWindowState(static_cast<int>(monitor_.Edge()), tile_.IsVisible(), &error);
  store_.Log(L"TaskTile shutting down.");
  launcher_.Destroy();
  tile_.Destroy();
  settingsWindow_.Destroy();
  icons_.Clear();
  if (hostWindow_ != nullptr) {
    DestroyWindow(hostWindow_);
    hostWindow_ = nullptr;
  }
  if (messageWindow_ != nullptr) {
    DestroyWindow(messageWindow_);
    messageWindow_ = nullptr;
  }
}

void Application::Reposition() {
  if (messageWindow_ == nullptr) return;
  monitor_.Refresh(messageWindow_, settings_);
  launcher_.SetStyle(settings_, monitor_.Dpi());
  if (settings_.showFloatingTile) {
    tile_.ApplyStyle(settings_);
    tile_.PlaceAt(monitor_.TileRect());
  } else if (tile_.IsVisible()) {
    tile_.Hide();
  }
  if (launcher_.IsOpen()) {
    if (settings_.showFloatingTile) {
      launcher_.ShowPanel(monitor_, false);
    } else {
      // Re-measure where it is. Anchoring to CursorPosition() here meant every settings change
      // dragged the shutter to wherever the mouse happened to be - over the settings window.
      launcher_.RelayoutNow();
    }
  }
}

void Application::RefreshLauncherItems() { RefreshLauncherItemsWith(-1, -1); }

void Application::RefreshLauncherItemsWith(int moveFrom, int moveTo) {
  std::vector<std::pair<std::wstring, bool>> cached;
  {
    std::lock_guard<std::mutex> guard(brokenLock_);
    cached.assign(brokenById_.begin(), brokenById_.end());
    if (GetTickCount64() - brokenTick_ > 5000) RequestBrokenFlagsRefresh();
  }
  // The shutter shows one screen at a time: only the entries that live on the screen on show are
  // handed over, and their ids are kept in the same order so a click can be mapped back to the one
  // entry it means.
  const int page = std::max(0, launcher_.Page());
  std::vector<LauncherItem> items;
  pageIds_.clear();
  items.reserve(apps_.Size());
  for (const AppEntry& entry : apps_.Items()) {
    const int shown = moveFrom >= 0 ? PageAfterMove(entry.page, moveFrom, moveTo) : entry.page;
    if (shown != page) continue;
    LauncherItem item;
    item.id = entry.id;
    item.name = entry.name;
    item.iconPath = entry.EffectiveIconPath();
    item.iconIndex = entry.iconIndex;
    item.broken = false;  // until the background check says otherwise
    for (const auto& pair : cached) {
      if (pair.first == entry.id) {
        item.broken = pair.second;
        break;
      }
    }
    pageIds_.push_back(entry.id);
    items.push_back(std::move(item));
  }
  launcher_.SetItems(std::move(items));
}

int Application::GlobalIndex(size_t local) const {
  if (local >= pageIds_.size()) return -1;
  return apps_.IndexOf(pageIds_[local]);
}

bool Application::PinTaskbar(std::wstring* detail) {
  std::wstring shortcut;
  std::wstring error;
  if (!TaskbarPin::EnsureShortcut(&shortcut, &error)) {
    if (detail) *detail = error;
    return false;
  }

  // 1) the supported route. Windows shows its own confirmation sheet; nothing of ours appears, and
  //    the result is Windows' own answer rather than a guess from the registry.
  std::wstring managerDetail;
  if (TaskbarPin::RequestPinViaTaskbarManager(&managerDetail)) {
    store_.Log(L"Taskbar pin: TaskbarManager - " + managerDetail);
    if (detail) *detail = managerDetail;
    return true;
  }
  store_.Log(L"Taskbar pin: TaskbarManager - " + managerDetail);

  // 2) the shell verb: honoured on some builds, and it costs 300 ms to ask.
  std::wstring verbDetail;
  if (TaskbarPin::AttemptPin(&verbDetail)) {
    store_.Log(L"Taskbar pin: shell verb - " + verbDetail);
    if (detail) *detail = verbDetail;
    return true;
  }

  // 3) last resort: the automation of Windows' own Start menu. Writing the shell's pin list was
  // measured not to work and to endanger the pins that are already there, so it is not used.
  store_.Log(L"Taskbar pin: shell verb refused - " + verbDetail + L". Using the Start menu.");
  std::wstring uiDetail;
  const bool pinned = PinThroughShell::PinFromStartMenu(L"TaskTile", &uiDetail);
  store_.Log(std::wstring(L"Taskbar pin: Start menu route ") + (pinned ? L"succeeded" : L"failed") +
             L" - " + uiDetail);
  const bool pinnedNow = pinned || TaskbarPin::IsPinnedToTaskbar();
  if (detail) *detail = uiDetail;
  return pinnedNow;
}

bool Application::PinViaManagerInProcess(std::wstring* detail) {
  if (overlayWindow_ != nullptr) ShowWindow(overlayWindow_, SW_HIDE);
  std::wstring managerDetail;
  const bool pinned = TaskbarPin::RequestPinViaTaskbarManager(&managerDetail);
  if (overlayWindow_ != nullptr) {
    ShowWindow(overlayWindow_, SW_SHOWNOACTIVATE);
    RepositionIconOverlay();
  }
  store_.Log(std::wstring(L"Taskbar pin (settings): ") + (pinned ? L"pinned" : L"not pinned") +
             L" - " + managerDetail);
  if (detail) *detail = managerDetail;
  return pinned;
}

bool Application::RunPinHelper(std::wstring* detail) {
  const std::wstring exe = ExePath().wstring();
  std::wstring commandLine = L"\"" + exe + L"\" --pin-only";
  std::vector<wchar_t> buffer(commandLine.begin(), commandLine.end());
  buffer.push_back(L'\0');
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(exe.c_str(), buffer.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                      nullptr, nullptr, &startup, &process)) {
    if (detail) *detail = L"the pin helper could not be started (" + std::to_wstring(GetLastError()) + L")";
    return false;
  }
  WaitForSingleObject(process.hProcess, 30000);
  DWORD exitCode = 1;
  GetExitCodeProcess(process.hProcess, &exitCode);
  CloseHandle(process.hProcess);
  CloseHandle(process.hThread);
  const bool pinnedNow = TaskbarPin::IsPinnedToTaskbar();
  if (detail) {
    *detail = pinnedNow ? L"pinned" : L"the pin helper did not leave a pin behind";
  }
  store_.Log(std::wstring(L"Taskbar pin helper: exit ") + std::to_wstring(exitCode) +
             (pinnedNow ? L", pinned" : L", not pinned"));
  return pinnedNow;
}

void Application::MaybeRefreshButtonRect(ULONGLONG minSpacingMs) {
  const ULONGLONG now = GetTickCount64();
  if (now - lastRectRequestTick_ < minSpacingMs) return;
  lastRectRequestTick_ = now;
  RequestTaskbarButtonRectRefresh();
}

void Application::RequestBrokenFlagsRefresh() {
  if (brokenRefreshing_.exchange(true)) return;
  // Snapshot what the worker needs; entries are only touched from the UI thread.
  std::vector<AppEntry> snapshot = apps_.Items();
  std::thread([this, snapshot = std::move(snapshot)]() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::unordered_map<std::wstring, bool> result;
    for (const AppEntry& entry : snapshot) {
      result[entry.id] = !ShellLaunch::TargetExists(entry);
    }
    CoUninitialize();
    {
      std::lock_guard<std::mutex> guard(brokenLock_);
      brokenById_ = std::move(result);
      brokenTick_ = GetTickCount64();
    }
    brokenRefreshing_.store(false);
    if (messageWindow_ != nullptr) PostMessageW(messageWindow_, kBrokenFlagsMessage, 0, 0);
  }).detach();
}

void Application::ToggleLauncher() { ToggleLauncherAtPoint(CursorPosition()); }

void Application::ToggleLauncherAtPoint(POINT screenPoint) {
  // While the settings window is open it is the application's window on the taskbar, and the shutter
  // on screen is its live preview. A click there (or the hotkey) belongs to the settings window:
  // bring it forward, restored if it was minimized. Opening the shutter over the icon first only
  // flashed it at the icon for a few milliseconds, because the settings window's own activation
  // immediately pulled it back to the corner; closing here rolled the preview up under the pointer.
  if (settingsWindow_.IsVisible()) {
    store_.Log(L"Taskbar button: the settings window is open, bringing it forward.");
    ForceSettingsForeground();
    if (!launcher_.IsOpen()) BeginSettingsPreview();   // restored: the preview rolls back out
    return;
  }
  if (launcher_.IsOpen()) {
    CloseLauncher(true);
  } else {
    OpenLauncherAtPoint(screenPoint);
  }
}

void Application::OpenLauncher() { OpenLauncherAtPoint(CursorPosition()); }

void Application::OpenLauncherAtPoint(POINT screenPoint) {
  if (messageWindow_ == nullptr) return;
  // A normal open is never the preview: the shutter unrolls from the icon.
  if (!settingsWindow_.IsVisible()) launcher_.SetPreviewMode(false);
  // The click that opens the panel is often one of ours (taskbar button, tile): never hand the
  // foreground back to our own hidden helper windows when the panel closes.
  {
    HWND foreground = GetForegroundWindow();
    DWORD foregroundPid = 0;
    if (foreground != nullptr) GetWindowThreadProcessId(foreground, &foregroundPid);
    previousForeground_ = foregroundPid == GetCurrentProcessId() ? nullptr : foreground;
  }
  RefreshLauncherItems();
  monitor_.Refresh(messageWindow_, settings_);
  launcher_.SetStyle(settings_, monitor_.Dpi());
  // Move the overlay onto the icon before measuring, from the cache only. Asking the shell for the
  // rectangle here took ~150 ms on the UI thread - every single open - which delayed the first
  // painted frame and put the busy cursor over the icon at exactly the moment of the click.
  {
    RECT fresh{};
    if (GetTaskbarButtonRectCached(&fresh, 30000)) {
      RepositionIconOverlay();
    } else {
      RequestTaskbarButtonRectRefresh();
    }
  }
  if (settings_.showFloatingTile) {
    launcher_.ShowPanel(monitor_, settings_.animationEnabled);
    return;
  }

  // Shutter: unroll from the taskbar edge. The pinned button's rectangle is not exposed by
  // Windows, so the click position is the anchor; if the request did not come from the
  // taskbar (Start menu, jump list, second instance), fall back to the tray side.
  POINT anchor = screenPoint;
  const RECT bar = monitor_.Taskbar().rect;
  const RECT work = monitor_.WorkArea();
  const int slack = Scale(16, monitor_.Dpi());
  const bool onTaskbar = screenPoint.x >= bar.left - slack && screenPoint.x <= bar.right + slack &&
                         screenPoint.y >= bar.top - slack && screenPoint.y <= bar.bottom + slack;
  if (!onTaskbar) {
    // Not a click on the taskbar (hotkey, jump list, Start menu): the shutter still belongs under
    // our own pinned icon, so ask the shell for that button's rectangle. Only when the shell
    // cannot tell us - the app has no button yet - fall back to the tray side of the taskbar.
    POINT button{};
    if (FindTaskbarButtonCenter(L"TaskTile.Launcher", &button)) {
      anchor = button;
      store_.Log(L"Shutter anchor: using the taskbar button at (" + std::to_wstring(button.x) +
                 L"," + std::to_wstring(button.y) + L").");
    } else {
      anchor.x = static_cast<LONG>(work.right) - Scale(64, monitor_.Dpi());
      anchor.y = bar.top - 4;
      store_.Log(L"Shutter anchor: taskbar button not found, using the tray side.");
    }
  }
  store_.Log(L"Shutter anchor=(" + std::to_wstring(anchor.x) + L"," + std::to_wstring(anchor.y) +
             L") cursor=(" + std::to_wstring(screenPoint.x) + L"," +
             std::to_wstring(screenPoint.y) + L") taskbar=" + std::to_wstring(bar.top) + L".." +
             std::to_wstring(bar.bottom) + L" onTaskbar=" + (onTaskbar ? L"yes" : L"no"));
  // The click was the user's: full screen or not, the shutter stays until it is dismissed.
  userOpenedShutter_ = true;
  shutterOpenTick_ = GetTickCount64();
  launcher_.ShowAtTaskbarPoint(anchor, monitor_, settings_.animationEnabled);

  // The settings window is a live preview of this panel. Clicking the icon while it is open must
  // bring both up - otherwise a full-screen app in front leaves it buried behind.
  if (settingsWindow_.IsVisible() && settingsWindow_.Hwnd() != nullptr) {
    // If it was minimized (the taskbar icon is also this window's button), SW_SHOW would leave it
    // minimized: restore it so the click brings it back instead of appearing to do nothing.
    HWND settings = settingsWindow_.Hwnd();
    ShowWindow(settings, IsIconic(settings) ? SW_RESTORE : SW_SHOW);
    ForceForeground(settings);
  }
}

void Application::ShowAddDialog(int page) {
  std::vector<std::wstring> paths;
  if (dialogs::PickApplicationFiles(launcher_.IsOpen() ? launcher_.Hwnd() : messageWindow_,
                                    &paths)) {
    AddDroppedFiles(std::move(paths), page);
  }
}

void Application::EnsureTaskbarPresence() {
  std::wstring shortcutPath;
  std::wstring error;
  if (!TaskbarPin::EnsureShortcut(&shortcutPath, &error)) {
    store_.Log(L"Taskbar shortcut: " + error);
    return;
  }
  TaskbarPin::AddJumpListTasks(ExePath().wstring());
  // Every TaskTile shortcut gets the process's AppUserModel.ID: a shortcut the user pinned by hand
  // then IS this application, so clicking it does not grow a second taskbar button.
  {
    const int repaired = TaskbarPin::RepairShortcutAppIds(ExePath().wstring());
    if (repaired > 0) {
      store_.Log(L"Taskbar pin: gave " + std::to_wstring(repaired) +
                 L" shortcut(s) the TaskTile app id so they group under one icon.");
    }
  }

  const bool pinned = TaskbarPin::IsPinnedToTaskbar();
  store_.Log(std::wstring(L"Taskbar shortcut: ") + shortcutPath +
             (pinned ? L" (pinned)" : L" (not pinned yet)"));

  if (pinned || settings_.pinHintShown) return;
  // Pin quietly on the first start after installing: Windows only allows this through its own UI, so
  // the Start menu flashes for a moment - doing it here means the user never has to ask for it, and
  // never sees it while working in the settings window.
  std::wstring pinDetail;
  if (PinTaskbar(&pinDetail)) {
    store_.Log(L"Taskbar pin: pinned at startup - " + pinDetail);
    return;
  }
  store_.Log(L"Taskbar pin: could not pin automatically - " + pinDetail);
  settings_.pinHintShown = true;
  std::wstring saveError;
  store_.SaveSettings(settings_, &saveError);
  std::wstring revealError;
  TaskbarPin::RevealShortcut(&revealError);
  dialogs::ShowInfo(
      nullptr, L"Pin TaskTile to the taskbar",
      L"Windows refused the automatic pin (" + pinDetail +
          L").\n\nTo do it yourself: press Win, type TaskTile, right-click the result and choose "
          L"\"Pin to taskbar\". The pinned icon keeps the normal app-icon size, survives restarts, "
          L"works while TaskTile is closed, and a click unrolls the launcher above it.");
}

void Application::UpdateGlobalHotkey() {
  if (messageWindow_ == nullptr) return;
  UnregisterHotKey(messageWindow_, kHotkeyId);
  if (!settings_.hotkeyEnabled) {
    store_.Log(L"Global hotkey: off");
    return;
  }
  if (RegisterHotKey(messageWindow_, kHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
    store_.Log(L"Global hotkey: Ctrl+Alt+Space");
  } else {
    store_.Log(L"Global hotkey: unavailable (error " + std::to_wstring(GetLastError()) + L")");
  }
  UnregisterHotKey(messageWindow_, kSettingsHotkeyId);
  if (RegisterHotKey(messageWindow_, kSettingsHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT,
                     VK_OEM_COMMA)) {
    store_.Log(L"Settings hotkey: Ctrl+Alt+Comma");
  }
}

void Application::CloseLauncher(bool animate) {
  shutterOpenTick_ = 0;
  userOpenedShutter_ = false;
  launcher_.Close(animate);
}

void Application::ApplySettings(const Settings& settings, bool persist) {
  Settings next = settings;
  SettingsSanitize(next);

  if (next.startWithWindows != settings_.startWithWindows) {
    std::wstring error;
    const bool ok = next.startWithWindows
                        ? StartupRegistrar::Enable(ExePath().wstring(), &error)
                        : StartupRegistrar::Disable(&error);
    if (!ok) {
      store_.Log(L"Startup registration change failed: " + error);
      dialogs::ShowError(settingsWindow_.IsVisible() ? GetActiveWindow() : nullptr, L"TaskTile",
                         error);
    }
  }

  // Only redo the expensive plumbing when the group of settings it belongs to actually changed.
  // Dragging a glow or transparency slider fires this dozens of times a second; re-registering the
  // hotkey, re-creating the taskbar window or re-measuring the shutter on every tick is what made
  // the live preview feel sticky.
  const Settings previous = settings_;
  const bool themeChanged = previous.theme != next.theme || previous.colorMode != next.colorMode;
  // The colour *mode* matters too: switching Adaptive -> Custom with the colour that was already
  // stored used to change nothing, which read as "custom colours are ignored".
  const bool accentChanged = themeChanged || previous.hasCustomAccent != next.hasCustomAccent ||
                             previous.customAccent != next.customAccent ||
                             previous.colorMode != next.colorMode;
  const bool scrollbarChanged = previous.scrollbarColor != next.scrollbarColor ||
                                previous.scrollbarOpacity != next.scrollbarOpacity ||
                                previous.scrollbarGlow != next.scrollbarGlow ||
                                previous.scrollbarWidth != next.scrollbarWidth ||
                                previous.scrollbarColorMode != next.scrollbarColorMode;
  const bool visualChanged = accentChanged || scrollbarChanged ||
                             previous.launcherAnimation != next.launcherAnimation ||
                             previous.glowEnabled != next.glowEnabled ||
                             previous.glowIntensity != next.glowIntensity ||
                             previous.transparency != next.transparency ||
                             previous.cornerRadius != next.cornerRadius;
  const bool typographyChanged = previous.uiTextScale != next.uiTextScale ||
                                 previous.uiTextWeight != next.uiTextWeight;
  const bool fontsChanged = previous.appFontFamily != next.appFontFamily ||
                            previous.launcherItemFontFamily != next.launcherItemFontFamily;
  const bool launcherLayoutChanged =
      previous.pagerAtBottom != next.pagerAtBottom ||
      previous.launcherWidth != next.launcherWidth ||
      previous.launcherMaxHeight != next.launcherMaxHeight ||
      previous.launcherItemFontSize != next.launcherItemFontSize ||
      previous.launcherItemIconSize != next.launcherItemIconSize || fontsChanged ||
      previous.cornerRadius != next.cornerRadius;
  const bool hotkeyChanged = previous.hotkeyEnabled != next.hotkeyEnabled;
  const bool placementChanged =
      previous.automaticTaskbarDetection != next.automaticTaskbarDetection ||
      previous.monitorMode != next.monitorMode || previous.offsetX != next.offsetX ||
      previous.offsetY != next.offsetY || previous.tileWidth != next.tileWidth ||
      previous.tileHeight != next.tileHeight ||
      previous.showFloatingTile != next.showFloatingTile;
  const bool cachingChanged = previous.iconCacheEnabled != next.iconCacheEnabled ||
                              previous.maxIconCacheSize != next.maxIconCacheSize;

  settings_ = next;
  launcher_.ApplyActionsPlacement(settings_.launcherActionsPlacement);
  launcher_.ApplyPagerPlacement(settings_.pagerAtBottom);
  launcher_.ApplyActionOrder(settings_.launcherActionsOrder);
  if (fontsChanged) Gfx::SetInterfaceFont(next.appFontFamily);
  if (hotkeyChanged) UpdateGlobalHotkey();
  if (accentChanged) {
    Theme::Instance().ApplySettings(settings_);
  } else if (visualChanged) {
    // Glow, transparency and corner radius do not depend on the system accent: rebuilding the
    // palette is enough, and it avoids two registry reads per slider tick.
    Theme::Instance().ApplyAppearance(settings_);
  }
  // The bar colour in Custom mode is the accent: derive it here, where the live accent has just
  // been resolved, so a rotating or per-theme accent keeps the bar in step with no extra UI state.
  if (settings_.scrollbarColorMode == L"Custom" && settings_.scrollbarFollowAccent) {
    const unsigned accentNow = Theme::Instance().Accent() & 0xFFFFFF;
    if (settings_.scrollbarColor != accentNow) {
      settings_.scrollbarColor = accentNow;
      launcher_.SetStyle(settings_, monitor_.Dpi());
      launcher_.Repaint();
    }
  }
  if (cachingChanged) icons_.Configure(settings_.iconCacheEnabled, settings_.maxIconCacheSize);
  if (placementChanged) {
    UpdateTaskbarButton();
    Reposition();
  }
  if (visualChanged || fontsChanged) {
    if (tile_.IsVisible()) tile_.Repaint();
    launcher_.Repaint();
  }
  SyncAccentDrift();
  if (typographyChanged) settingsWindow_.SetTypography(next.uiTextScale, next.uiTextWeight);
  if (fontsChanged) settingsWindow_.Repaint();
  if (settings_.showFloatingTile && !fullscreen_) {
    tile_.Show();
    tile_.Repaint();
  } else if (!settings_.showFloatingTile) {
    tile_.Hide();
  }
  if (launcher_.IsOpen()) {
    if (cachingChanged) launcher_.InvalidateIcons();
    // The panel keeps its own copy of the settings; without this a glow or transparency change
    // would never reach its palette.
    launcher_.SetStyle(settings_, monitor_.Dpi());
    if (launcherLayoutChanged) {
      // Re-measure in place: ShowPanel would re-anchor the panel and flash it under the settings
      // window, which is exactly what a live preview must not do.
      launcher_.RelayoutNow();
    }
    launcher_.Repaint();
  }

  if (persist) {
    // Writing settings.json on every tick of a stepper is slow enough to be felt. The write is
    // deferred a moment so a drag lands as one file, and the last value always wins - but it is
    // flushed before the process exits, so nothing is lost.
    settingsDirty_ = true;
    SetTimer(messageWindow_, kSaveSettingsTimerId, kSaveSettingsDelayMs, nullptr);
  }
}

void Application::AddDroppedFiles(std::vector<std::wstring> paths, int page) {
  if (paths.empty()) return;
  std::vector<std::wstring> failures;
  size_t added = 0;
  // The requested screen is clamped here too: a drop can arrive right after the screen count was
  // lowered, and an entry on a screen that no longer exists is invisible everywhere.
  const int screens = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));

  for (const std::wstring& raw : paths) {
    const std::filesystem::path path(raw);
    if (!IsSupportedPath(path)) {
      failures.push_back(L"\"" + raw + L"\" is not an .exe, .lnk, .url file or a folder.");
      continue;
    }
    if (!PathExists(path)) {
      failures.push_back(L"\"" + raw + L"\" no longer exists.");
      continue;
    }

    AppEntry entry;
    entry.target = path.wstring();
    entry.sourcePath = path.wstring();
    entry.kind = KindFromPath(path);
    entry.name = DisplayNameFromFile(path);
    // A new item lands on the screen that is on show, which is the one the user is looking at -
    // unless the Applications page asked for a particular screen.
    entry.page = std::clamp(page < 0 ? std::max(0, launcher_.Page()) : page, 0, screens - 1);

    if (entry.kind == L"lnk") {
      // Keep the shortcut as the launch target so arguments, working directory and
      // special shell properties survive.
      const ShortcutInfo info = ShellLaunch::ReadShortcut(entry.target);
      // The name stays the shortcut's own name, the one Explorer shows. Its description is text
      // the vendor wrote: Chrome's shortcut is "Google Chrome" but describes itself as
      // "Access the Internet", and that is not a name for a row.
      if (entry.name == L"Application" && !info.description.empty()) entry.name = info.description;
      entry.workingDir = info.workingDir;
      if (!info.iconPath.empty()) {
        entry.iconPath = info.iconPath;
        entry.iconIndex = info.iconIndex;
      }
    } else if (entry.kind == L"exe") {
      entry.workingDir = path.parent_path().wstring();
    }

    std::wstring error;
    if (!apps_.Add(std::move(entry), &error)) {
      failures.push_back(error);
      continue;
    }
    ++added;
  }

  store_.Log(L"Drop: " + std::to_wstring(added) + L" of " + std::to_wstring(paths.size()) +
             L" path(s) added, " + std::to_wstring(failures.size()) + L" skipped.");
  if (added > 0) {
    SaveModel();
    RefreshLauncherItems();
    if (!launcher_.IsOpen()) OpenLauncher();
    launcher_.Repaint();
  }
  if (!failures.empty()) {
    store_.Log(L"Drop: skipped - " + Join(failures, L" | "));
    dialogs::ShowError(nullptr, L"TaskTile", Join(failures, L"\n"));
  }
}

void Application::ActivateItem(size_t index) {
  const int global = GlobalIndex(index);
  if (global < 0) return;
  const AppEntry entry = apps_.Items()[static_cast<size_t>(global)];
  if (!ShellLaunch::TargetExists(entry)) {
    dialogs::ShowError(launcher_.Hwnd(), L"TaskTile",
                       L"\"" + entry.name + L"\" cannot be started.\n\nThe target no longer exists:\n" +
                           entry.target + L"\n\nRight-click the entry to remove it from the launcher.");
    RefreshLauncherItems();
    return;
  }

  const LaunchOutcome outcome = ShellLaunch::Run(entry, false);
  if (outcome.ok) {
    if (settings_.closeAfterLaunch) CloseLauncher(true);
  } else {
    ReportLaunch(outcome);
  }
}

void Application::ReportLaunch(const LaunchOutcome& outcome) {
  store_.Log(L"Launch failed: " + outcome.message);
  dialogs::ShowError(launcher_.IsOpen() ? launcher_.Hwnd() : nullptr, L"TaskTile", outcome.message);
}

void Application::ShowItemMenu(size_t index, POINT screenPoint) {
  const int global = GlobalIndex(index);
  if (global < 0) return;
  const AppEntry entry = apps_.Items()[static_cast<size_t>(global)];
  const MenuCommand command = Menus::ShowEntryMenu(launcher_.Hwnd(), screenPoint, entry);
  HandleEntryCommand(command, static_cast<size_t>(global));
}

void Application::ShowTileMenu(POINT screenPoint) {
  const MenuCommand command = Menus::ShowTileMenu(tile_.Hwnd(), screenPoint, !apps_.Empty());
  if (command == MenuCommand::None) return;
  if (command == MenuCommand::AddApplication) {
    std::vector<std::wstring> paths;
    if (dialogs::PickApplicationFiles(tile_.Hwnd(), &paths)) AddDroppedFiles(std::move(paths));
  } else if (command == MenuCommand::AddFolder) {
    std::vector<std::wstring> paths;
    if (dialogs::PickFolderPaths(tile_.Hwnd(), &paths)) AddDroppedFiles(std::move(paths));
  } else if (command == MenuCommand::RefreshIcons) {
    RefreshIcons();
  } else if (command == MenuCommand::OpenSettings) {
    ShowSettingsWindow();
  } else if (command == MenuCommand::ExitTaskTile) {
    Exit();
  }
}

void Application::ShowLauncherMenu(POINT screenPoint) {
  // The four commands (Add / Refresh / Settings / Exit) are buttons in the shutter's own strip, so a
  // right-click on the icon only has to bring the shutter up.
  if (!launcher_.IsOpen()) {
    launcher_.SetPassiveOpen(false);
    OpenLauncherAtPoint(screenPoint);
  } else {
    launcher_.Repaint();
  }
}

void Application::HandleEntryCommand(MenuCommand command, size_t index) {
  if (command == MenuCommand::None || index >= apps_.Size()) return;
  switch (command) {
    case MenuCommand::Open:
      ActivateItem(index);
      break;
    case MenuCommand::OpenAsAdministrator: {
      const AppEntry entry = apps_.Items()[index];
      const LaunchOutcome outcome = ShellLaunch::Run(entry, true);
      if (outcome.ok) {
        if (settings_.closeAfterLaunch) CloseLauncher(true);
      } else {
        ReportLaunch(outcome);
      }
      break;
    }
    case MenuCommand::Rename:
      RenameItem(index);
      break;
    case MenuCommand::ChangeIcon:
      ChangeIcon(index);
      break;
    case MenuCommand::OpenFileLocation: {
      const LaunchOutcome outcome = ShellLaunch::RevealInExplorer(apps_.Items()[index]);
      if (!outcome.ok) dialogs::ShowError(nullptr, L"TaskTile", outcome.message);
      break;
    }
    case MenuCommand::RefreshIcon: {
      const AppEntry& entry = apps_.Items()[index];
      icons_.Invalidate(entry.EffectiveIconPath());
      launcher_.InvalidateIcons();
      break;
    }
    case MenuCommand::RemoveFromLauncher:
      RemoveItem(index);
      break;
    default:
      break;
  }
}

void Application::RenameItem(size_t index) {
  if (index >= apps_.Size()) return;
  const AppEntry entry = apps_.Items()[index];
  std::wstring newName;
  if (!dialogs::PromptForText(launcher_.IsOpen() ? launcher_.Hwnd() : tile_.Hwnd(),
                              L"Rename application", entry.name, &newName)) {
    return;
  }
  if (!apps_.Rename(entry.id, newName)) {
    dialogs::ShowError(nullptr, L"TaskTile", L"The name cannot be empty.");
    return;
  }
  SaveModel();
  RefreshLauncherItems();
  launcher_.Repaint();
}

void Application::ChangeIcon(size_t index) {
  if (index >= apps_.Size()) return;
  const AppEntry entry = apps_.Items()[index];
  std::wstring path;
  if (!dialogs::PickIconFile(launcher_.IsOpen() ? launcher_.Hwnd() : tile_.Hwnd(), &path)) return;
  if (!apps_.SetIcon(entry.id, path, 0)) return;
  icons_.Invalidate(entry.EffectiveIconPath());
  icons_.Invalidate(path);
  launcher_.InvalidateIcons();
  SaveModel();
  RefreshLauncherItems();
  launcher_.Repaint();
}

void Application::RemoveItem(size_t index) {
  if (index >= apps_.Size()) return;
  const AppEntry entry = apps_.Items()[index];
  apps_.Remove(entry.id);
  icons_.Invalidate(entry.EffectiveIconPath());
  SaveModel();
  RefreshLauncherItems();
  launcher_.InvalidateIcons();
  launcher_.Repaint();
  store_.Log(L"Removed launcher entry \"" + entry.name + L"\" (file untouched: " + entry.target + L")");
}

void Application::RefreshIcons() {
  // Dropping our own caches is not enough: the shell keeps the last picture it drew for a path, so
  // an app whose .exe was replaced would come back byte for byte identical. Telling the shell each
  // item changed makes the re-extraction read the file again.
  for (const AppEntry& entry : apps_.Items()) {
    const std::wstring file = entry.EffectiveIconPath();
    if (!file.empty()) {
      SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, file.c_str(), nullptr);
    }
  }
  icons_.Clear();
  launcher_.InvalidateIcons();
  RefreshLauncherItems();
  launcher_.PulseRefresh();
  launcher_.Repaint();
  store_.Log(L"Icons: refreshed " + std::to_wstring(apps_.Size()) + L" entries from disk.");
}

void Application::ClearIconCache() {
  const size_t had = icons_.Count();
  icons_.Clear();
  // Builds before the memory-only cache left PNGs here; a "clear" must take them too.
  size_t removed = 0;
  std::error_code error;
  const std::filesystem::path folder = store_.DataDir() / L"Icons";
  for (const auto& item : std::filesystem::directory_iterator(folder, error)) {
    std::error_code inner;
    if (std::filesystem::remove_all(item.path(), inner) != 0) ++removed;
  }
  for (const AppEntry& entry : apps_.Items()) {
    const std::wstring file = entry.EffectiveIconPath();
    if (!file.empty()) {
      SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, file.c_str(), nullptr);
    }
  }
  launcher_.InvalidateIcons();
  launcher_.WarmIcons();
  launcher_.Repaint();
  store_.Log(L"Icons: cache cleared - " + std::to_wstring(had) + L" cached, " +
             std::to_wstring(removed) + L" file(s) removed, " +
             std::to_wstring(apps_.Size()) + L" entries re-read.");
}

void Application::SaveModel() {
  std::wstring error;
  if (!store_.SaveApps(apps_, &error)) {
    store_.Log(L"apps.json save failed: " + error);
    dialogs::ShowError(nullptr, L"TaskTile", error);
  }
}


std::vector<std::pair<std::wstring, std::wstring>> Application::AddedFonts() {
  std::vector<std::pair<std::wstring, std::wstring>> fonts;
  const std::filesystem::path folder = store_.DataDir() / L"Fonts";
  std::error_code error;
  if (!std::filesystem::exists(folder, error)) return fonts;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    if (!entry.is_regular_file()) continue;
    std::wstring extension = entry.path().extension().wstring();
    for (wchar_t& c : extension) c = static_cast<wchar_t>(towlower(c));
    if (extension != L".ttf" && extension != L".otf" && extension != L".ttc") continue;
    // The family is whatever the file registered as; only files we can name are listed.
    const std::wstring family = Gfx::FamilyForFile(entry.path().wstring());
    if (family.empty()) continue;
    fonts.emplace_back(family, entry.path().filename().wstring());
  }
  std::sort(fonts.begin(), fonts.end());
  return fonts;
}

void Application::RemoveAddedFont(const std::wstring& family) {
  const std::filesystem::path folder = store_.DataDir() / L"Fonts";
  std::error_code error;
  if (!std::filesystem::exists(folder, error)) return;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    if (!entry.is_regular_file()) continue;
    if (Gfx::FamilyForFile(entry.path().wstring()) != family) continue;
    RemoveFontResourceExW(entry.path().wstring().c_str(), FR_PRIVATE, nullptr);
    std::filesystem::remove(entry.path(), error);
    store_.Log(L"Fonts: removed " + entry.path().filename().wstring());
    // Fall back to the interface family so the UI never points at a face that is gone.
    if (settings_.appFontFamily == family) {
      settings_.appFontFamily = Gfx::InterfaceFont();
      ApplySettings(settings_, true);
    }
    if (settings_.launcherItemFontFamily == family) {
      settings_.launcherItemFontFamily = L"";
      ApplySettings(settings_, true);
    }
    return;
  }
}

void Application::RegisterCustomFonts() {
  // Every font file the user dropped into <data>/Fonts is registered for this process only, so the
  // list in the settings window contains it and the chosen family resolves.
  const std::filesystem::path folder = store_.DataDir() / L"Fonts";
  std::error_code error;
  if (!std::filesystem::exists(folder, error)) return;
  int registered = 0;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    if (!entry.is_regular_file()) continue;
    std::wstring extension = entry.path().extension().wstring();
    for (wchar_t& c : extension) c = static_cast<wchar_t>(towlower(c));
    if (extension != L".ttf" && extension != L".otf" && extension != L".ttc") continue;
    if (!Gfx::RegisterFontFile(entry.path().wstring()).empty()) ++registered;
  }
  if (registered > 0) {
    store_.Log(L"Fonts: registered " + std::to_wstring(registered) + L" file(s) from " +
               folder.wstring());
  }
}

std::wstring Application::PickCustomFontFile() {
  store_.Log(L"Fonts: picker opened");
  ComPtr<IFileOpenDialog> dialog;
  const HRESULT created = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog));
  if (FAILED(created)) {
    store_.Log(L"Fonts: CoCreateInstance failed 0x" + std::to_wstring(static_cast<unsigned>(created)));
    return std::wstring();
  }
  const COMDLG_FILTERSPEC filters[] = {{L"Font files", L"*.ttf;*.otf;*.ttc"}};
  dialog->SetFileTypes(1, filters);
  dialog->SetTitle(L"Choose a font for TaskTile");
  // The dialog needs a foreground, non-NOACTIVATE owner, or it opens behind everything.
  HWND owner = settingsWindow_.IsVisible() ? settingsWindow_.Hwnd() : messageWindow_;
  if (owner != nullptr) {
    SetForegroundWindow(owner);
    BringWindowToTop(owner);
  }
  const HRESULT shown = dialog->Show(owner);
  if (FAILED(shown)) {
    store_.Log(L"Fonts: dialog Show failed 0x" + std::to_wstring(static_cast<unsigned>(shown)));
    return std::wstring();
  }
  ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(&item)) || item == nullptr) return std::wstring();
  PWSTR path = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || path == nullptr) {
    return std::wstring();
  }
  const std::filesystem::path source(path);
  CoTaskMemFree(path);

  const std::filesystem::path folder = store_.DataDir() / L"Fonts";
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  const std::filesystem::path target = folder / source.filename();
  if (source != target) {
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing,
                               error);
  }
  const std::wstring family = Gfx::RegisterFontFile(target.wstring());
  store_.Log(L"Fonts: added " + target.filename().wstring() + L" as \"" + family + L"\"");
  return family;
}

void Application::SyncAccentDrift() {
  // The drift runs only in Rotate mode; every other mode leaves the accent to Theme.
  if (messageWindow_ == nullptr) return;
  if (settings_.colorMode == L"Rotate") {
    if (accentTick_ == 0) accentTick_ = GetTickCount64();
    SetTimer(messageWindow_, kAccentDriftTimerId, 70, nullptr);
  } else {
    KillTimer(messageWindow_, kAccentDriftTimerId);
    accentTick_ = 0;
  }
  wchar_t line[96]{};
  swprintf_s(line, L"Accent: mode %s, resolved #%06X", settings_.colorMode.c_str(),
             Theme::Instance().Accent());
  store_.Log(line);   // one line per change: enough to audit a mode without spamming the log
}

void Application::UpdateAccentDrift() {
  if (settings_.colorMode != L"Rotate") {
    KillTimer(messageWindow_, kAccentDriftTimerId);
    return;
  }
  const ULONGLONG now = GetTickCount64();
  const double elapsed = accentTick_ == 0 ? 0.0 : static_cast<double>(now - accentTick_) / 1000.0;
  accentTick_ = now;
  accentHue_ = accentHue_ + elapsed * settings_.accentRotateSpeed;
  if (accentHue_ >= 1.0) accentHue_ -= std::floor(accentHue_);
  Theme::Instance().SetAccentOverride(AccentFromHue(accentHue_));
  // Only the surfaces that show the accent are repainted, so the drift stays cheap.
  settingsWindow_.Repaint();
  if (launcher_.IsOpen()) launcher_.Repaint();
}

void Application::BeginSettingsPreview() {
  // The settings window is where size and typography are decided, so the real shutter is unrolled
  // next to the taskbar while it is open: every change lands on the thing the user is configuring
  // instead of on a stand-in drawing. It is opened passively, so the settings window keeps the
  // foreground and nothing flickers.
  if (!settingsWindow_.IsVisible()) return;
  if (GetForegroundWindow() != settingsWindow_.Hwnd()) return;   // no preview behind other windows
  launcher_.SetPreviewMode(true);
  // Always, open or not: the settings window is opened from the shutter's own menu, so the shutter
  // is usually already on screen over its icon. It has to move to the corner anyway - otherwise the
  // live preview keeps covering the icon the user just clicked.
  launcher_.SetPassiveOpen(true);
  monitor_.Refresh(messageWindow_, settings_);
  launcher_.SetStyle(settings_, monitor_.Dpi());
  launcher_.ShowPreviewAtCorner(monitor_, launcher_.IsOpen() ? false : true);
}

void Application::FinishPreview() {
  // The preview is over: the shutter goes back to being a popup and rolls up. Whatever was just
  // changed is written out now.
  FlushPendingSettings();
  launcher_.SetPreviewMode(false);
  if (launcher_.IsOpen()) CloseLauncher(false);
}

void Application::FlushPendingSettings() {
  if (!settingsDirty_ || messageWindow_ == nullptr) return;
  KillTimer(messageWindow_, kSaveSettingsTimerId);
  settingsDirty_ = false;
  std::wstring error;
  if (!store_.SaveSettings(settings_, &error)) store_.Log(L"Settings save failed: " + error);
  ClampAppPagesToScreens();
}

// A shortcut's description is the vendor's own sentence, not a name: Chrome's shortcut is
// "Google Chrome" while its description reads "Access the Internet". Older builds saved that
// description as the row name, so those rows are put back to the shortcut's own name on load.
void Application::RepairShortcutNames() {
  bool changed = false;
  for (AppEntry& entry : apps_.Items()) {
    if (entry.kind != L"lnk" || entry.target.empty()) continue;
    const std::wstring stem = DisplayNameFromFile(std::filesystem::path(entry.target));
    if (entry.name.empty() || ToLower(entry.name) == ToLower(stem)) continue;
    const ShortcutInfo info = ShellLaunch::ReadShortcut(entry.target);
    if (info.description.empty() || ToLower(info.description) != ToLower(entry.name)) continue;
    store_.Log(L"Applications: renamed \"" + entry.name + L"\" to \"" + stem + L"\".");
    entry.name = stem;
    changed = true;
  }
  if (!changed) return;
  std::wstring error;
  if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
  RefreshLauncherItems();
  settingsWindow_.ReloadApps();
}

void Application::ClampAppPagesToScreens() {
  const int screens = std::max(1, std::clamp(settings_.launcherPageCount, 1, 9));
  bool changed = false;
  std::wstring moved;
  for (AppEntry& entry : apps_.Items()) {
    const int target = std::clamp(entry.page, 0, screens - 1);
    if (entry.page == target) continue;
    moved += (moved.empty() ? L"" : L", ") + entry.name;
    entry.page = target;
    changed = true;
  }
  if (!changed) return;
  std::wstring error;
  if (!store_.SaveApps(apps_, &error)) store_.Log(L"apps.json save failed: " + error);
  store_.Log(L"Applications: pulled onto screens 1-" + std::to_wstring(screens) + L": " + moved +
             L".");
  RefreshLauncherItems();
  settingsWindow_.ReloadApps();
}

void Application::ShowSettingsWindow() {
  // The window can be opened before any settings change: give it the typography up front, or the
  // first run shows the stored 135% in the slider while the page is still drawn at 100%.
  settingsWindow_.SetTypography(settings_.uiTextScale, settings_.uiTextWeight);
  settingsWindow_.Show(settings_);
  if (openSettingsPage_ >= 0) {   // --settings-apps and friends: land on that page
    settingsWindow_.SetPage(openSettingsPage_);
    store_.Log(L"Settings: page requested " + std::to_wstring(openSettingsPage_));
    openSettingsPage_ = -1;
  }
  if (testBarCustom_) {   // --test-scrollbar-custom: pick Custom on Scroll bar colour and see the row
    testBarCustom_ = false;
    settingsWindow_.SetPage(2);
    const int before = settingsWindow_.DebugControlCount();
    const bool clicked = settingsWindow_.DebugClickSegment(L"Scroll bar colour", 2);
    const int after = settingsWindow_.DebugControlCount();
    store_.Log(L"Bar custom: clicked=" + std::to_wstring(clicked ? 1 : 0) + L" controls " +
               std::to_wstring(before) + L" -> " + std::to_wstring(after));
  }
  if (testChipSwap_) {   // --test-chip-swap: swap two command chips so the slide can be inspected
    testChipSwap_ = false;
    settingsWindow_.SetPage(6);
    settingsWindow_.DebugSwapChips(0, 2);
    store_.Log(L"Chips: " + settingsWindow_.DebugChipReport());
  }
  if (testFontSelect_ >= 0) {   // --test-font-select=N: choose option N of the first font row
    settingsWindow_.SetPage(2);
    settingsWindow_.DebugSelectFontOption(testFontSelect_);
    testFontSelect_ = -1;
  }
  if (testAddFont_) {   // --test-add-font: click the + button of the first font row
    testAddFont_ = false;
    settingsWindow_.SetPage(2);
    settingsWindow_.DebugClickAddButton();
  }
  if (testCustomFont_) {   // --test-custom-font: click the "Custom font..." entry from code
    testCustomFont_ = false;
    settingsWindow_.SetPage(2);   // the font rows live on Appearance
    settingsWindow_.DebugChooseFirstPicker(0, L"font");   // the first *font* row, not the accent
  }
  if (openPickerForTest_ >= 0) {   // --test-flyout: open a picker so the flyout is on screen
    settingsWindow_.DebugOpenPicker(openPickerForTest_);
    openPickerForTest_ = -1;
    const RECT panel = settingsWindow_.DebugPickerPanel();
    store_.Log(L"Picker: scroll=" + std::to_wstring(settingsWindow_.DebugScroll()) +
               L" maxScroll=" + std::to_wstring(settingsWindow_.DebugMaxScroll()) +
               L" panel.top=" + std::to_wstring(panel.top) + L" panel.bottom=" +
               std::to_wstring(panel.bottom));
  }
  if (testLiveColour_) {   // --test-live-colour: click a swatch and read the live theme back
    testLiveColour_ = false;
    auto HexCode = [](unsigned v) {
      wchar_t buf[16]{};
      swprintf_s(buf, L"#%06X", v & 0xFFFFFF);
      return std::wstring(buf);
    };
    const bool accentOpen = settingsWindow_.DebugLivePick(0x2454C5, L"Accent colour");
    const unsigned accentNow = settings_.customAccent & 0xFFFFFF;
    const unsigned themeNow = Theme::Instance().Palette().accent & 0xFFFFFF;
    store_.Log(L"Live colour: accent row click kept picker open=" + std::wstring(accentOpen ? L"yes" : L"no") +
               L", draft accent=" + HexCode(accentNow) + L", theme accent=" + HexCode(themeNow));
    const bool barOpen = settingsWindow_.DebugLivePick(0x00D99A, L"Bar colour");
    store_.Log(L"Live colour: bar row click kept picker open=" + std::wstring(barOpen ? L"yes" : L"no") +
               L", scrollbar colour=" + HexCode(settings_.scrollbarColor & 0xFFFFFF));
  }
  if (testColourRounds_ > 0) {   // --test-colours=N: drive every picker, the way clicking it does
    settingsWindow_.DebugCycleControls(testColourRounds_);
    store_.Log(L"Settings: picker exercise finished, " + std::to_wstring(testColourRounds_) +
               L" rounds, window " + (settingsWindow_.IsVisible() ? L"alive" : L"GONE"));
    testColourRounds_ = 0;
  }
  if (testBeadColour_) {   // --test-bead-colour: the bead palette has to reach the setting
    testBeadColour_ = false;
    settingsWindow_.SetPage(7);
    store_.Log(L"Bead colour: " + settingsWindow_.DebugBeadColourRow());
    wchar_t hex[16]{};
    swprintf_s(hex, L"#%06X", settings_.pagerColour & 0xFFFFFF);
    store_.Log(std::wstring(L"Bead colour: stored setting is now ") + hex + L".");
  }
  if (testPagerGrid_) {   // --test-pager-grid: click every card, then land back on the shipped look
    testPagerGrid_ = false;
    settingsWindow_.SetPage(7);
    std::wstring report;
    int taken = 0;
    for (int i = 0; i < PagerStyleCount(); ++i) {
      const bool hit = settingsWindow_.DebugPickPager(i);
      if (hit) ++taken;
      report += hit ? L'1' : L'0';
    }
    store_.Log(L"Pager grid: " + std::to_wstring(taken) + L" of " +
               std::to_wstring(PagerStyleCount()) + L" cards took the click (" + report + L")");
    settingsWindow_.DebugPickPager(std::max(0, PagerStyleIndex(L"O")));   // the glass-orbs default
    store_.Log(L"Pager grid: stored style is now " + settings_.pagerStyle);
  }
  if (const wchar_t* line = GetCommandLineW()) {
    const std::wstring text = line;
    const std::wstring key = L"--test-screens=";
    const size_t at = text.find(key);
    if (at != std::wstring::npos) {
      const int pages = _wtoi(text.c_str() + at + key.size());
      const bool keepLast = text.find(L"--keep-first") == std::wstring::npos;
      const std::wstring before = PreviewRect();
      store_.Log(L"Screens rows: " + settingsWindow_.DebugScreenRows(pages, keepLast));
      // The real path only posts the relayout message; settle it here so the geometry below is the
      // one the user will see, not the frame before the strip came or went.
      launcher_.RelayoutNow();
      store_.Log(L"Screens rows: preview " + before + L" -> " + PreviewRect());
    }
  }
  if (const wchar_t* line = GetCommandLineW()) {
    const std::wstring text = line;
    const std::wstring key = L"--test-badge=";
    const size_t at = text.find(key);
    if (at != std::wstring::npos) {
      const int row = _wtoi(text.c_str() + at + key.size());
      store_.Log(L"Applications badge: " + settingsWindow_.DebugClickEntryBadge(row));
    }
  }
  if (const wchar_t* line = GetCommandLineW()) {
    const std::wstring text = line;
    const std::wstring key = L"--test-app-hold=";
    const size_t at = text.find(key);
    if (at != std::wstring::npos) {
      const int from = _wtoi(text.c_str() + at + key.size());
      const size_t comma = text.find(L',', at);
      const int to = comma == std::wstring::npos ? -1 : _wtoi(text.c_str() + comma + 1);
      store_.Log(L"Applications hold: " + settingsWindow_.DebugAppDrag(from, to, true));
    }
  }
  if (const wchar_t* line = GetCommandLineW()) {
    const std::wstring text = line;
    const std::wstring key = L"--test-app-drag=";
    const size_t at = text.find(key);
    if (at != std::wstring::npos) {
      const int from = _wtoi(text.c_str() + at + key.size());
      const size_t comma = text.find(L',', at);
      const int to = comma == std::wstring::npos ? -1 : _wtoi(text.c_str() + comma + 1);
      store_.Log(L"Applications drag: " + settingsWindow_.DebugAppDrag(from, to));
    }
  }
  if (const wchar_t* line = GetCommandLineW()) {
    const std::wstring text = line;
    const std::wstring key = L"--test-screen-op=";
    const size_t at = text.find(key);
    if (at != std::wstring::npos) {
      const std::wstring spec = text.substr(at + key.size());
      size_t from = 0;
      while (from <= spec.size()) {
        const size_t semi = spec.find(L';', from);
        const std::wstring op = spec.substr(from, semi == std::wstring::npos ? std::wstring::npos
                                                                            : semi - from);
        if (!op.empty()) store_.Log(L"Screens ui: " + settingsWindow_.DebugScreenOp(op));
        if (semi == std::wstring::npos) break;
        from = semi + 1;
      }
    }
  }
  if (const wchar_t* line = GetCommandLineW()) {
    const std::wstring text = line;
    if (text.find(L"--test-placement") != std::wstring::npos) {
      store_.Log(L"Placement: " + settingsWindow_.DebugPlacementToggle());
      store_.Log(L"Placement: live setting " +
                 std::wstring(settings_.pagerAtBottom ? L"below" : L"above") + L", launcher " +
                 launcher_.DebugPagerPlacement());
    }
  }
  ForceSettingsForeground();
  BeginSettingsPreview();
  if (const wchar_t* line = GetCommandLineW()) {
    // The screens test wants a placed preview to measure, and the preview only exists after the
    // block above, so it runs again here with the shutter already at its corner.
    const std::wstring text = line;
    const std::wstring key = L"--test-screens=";
    const size_t at = text.find(key);
    if (at != std::wstring::npos) {
      const int pages = _wtoi(text.c_str() + at + key.size());
      const std::wstring before = PreviewRect();
      launcher_.RelayoutNow();
      store_.Log(L"Screens preview: " + std::to_wstring(pages) + L" screens, " + before + L" -> " +
                 PreviewRect());
    }
    const std::wstring ddKey = L"--test-add-to-screen=";
    if (const size_t ddAt = std::wstring(line).find(ddKey); ddAt != std::wstring::npos) {
      const int option = _wtoi(std::wstring(line).c_str() + ddAt + ddKey.size());
      store_.Log(L"Add to screen: " + settingsWindow_.DebugAddToScreen(option));
    }
    if (std::wstring(line).find(L"--test-clear-cache") != std::wstring::npos) {
      store_.Log(L"Icons: " + settingsWindow_.DebugClickButton(L"Clear icon cache"));
      // Let the 1.6 s answer run its course: the button has to come back to its own name.
      const ULONGLONG until = GetTickCount64() + 1900;
      while (GetTickCount64() < until) {
        MSG pending{};
        while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE) != FALSE) {
          TranslateMessage(&pending);
          DispatchMessageW(&pending);
        }
        Sleep(10);
      }
      store_.Log(L"Icons: the button is back to '" + settingsWindow_.DebugClearCacheLabel() + L"'.");
    }
    const std::wstring dragKey = L"--test-drag=";
    if (const size_t dragAt = std::wstring(line).find(dragKey); dragAt != std::wstring::npos) {
      const std::wstring spec = std::wstring(line).c_str() + dragAt + dragKey.size();
      int v[4] = {0, 0, 0, 0};
      int found = 0;
      size_t from = 0;
      while (found < 4 && from <= spec.size()) {
        const size_t comma = spec.find(L',', from);
        v[found++] = _wtoi(spec.substr(from, comma == std::wstring::npos ? std::wstring::npos
                                                                       : comma - from).c_str());
        if (comma == std::wstring::npos) break;
        from = comma + 1;
      }
      if (found == 4) store_.Log(L"Test: " + settingsWindow_.DebugDrag(v[0], v[1], v[2], v[3]));
    }
    const std::wstring dragCancelKey = L"--test-drag-cancel=";
    if (const size_t dcAt = std::wstring(line).find(dragCancelKey); dcAt != std::wstring::npos) {
      const std::wstring spec = std::wstring(line).c_str() + dcAt + dragCancelKey.size();
      int v[4] = {0, 0, 0, 0};
      int found = 0;
      size_t from = 0;
      while (found < 4 && from <= spec.size()) {
        const size_t comma = spec.find(L',', from);
        v[found++] = _wtoi(spec.substr(from, comma == std::wstring::npos ? std::wstring::npos
                                                                       : comma - from).c_str());
        if (comma == std::wstring::npos) break;
        from = comma + 1;
      }
      if (found == 4) {
        store_.Log(L"Test: " + settingsWindow_.DebugDragCancel(v[0], v[1], v[2], v[3]));
      }
    }
    const std::wstring scrollKey = L"--test-scroll=";
    if (const size_t scrollAt = std::wstring(line).find(scrollKey); scrollAt != std::wstring::npos) {
      const int pixels = _wtoi(std::wstring(line).c_str() + scrollAt + scrollKey.size());
      store_.Log(L"Scroll: " + settingsWindow_.DebugScrollTo(pixels));
    }
    const std::wstring clickKey = L"--test-click=";
    if (const size_t clickAt = std::wstring(line).find(clickKey); clickAt != std::wstring::npos) {
      std::wstring spec = std::wstring(line).c_str() + clickAt + clickKey.size();
      // One or more points, separated by ';': a single run can walk a whole grid.
      size_t from = 0;
      while (from <= spec.size()) {
        const size_t semi = spec.find(L';', from);
        const std::wstring point = spec.substr(from, semi == std::wstring::npos ? std::wstring::npos
                                                                            : semi - from);
        const size_t comma = point.find(L',');
        if (comma != std::wstring::npos) {
          const int cx = _wtoi(point.substr(0, comma).c_str());
          const int cy = _wtoi(point.substr(comma + 1).c_str());
          store_.Log(L"Test: " + settingsWindow_.DebugClick(cx, cy));
        }
        if (semi == std::wstring::npos) break;
        from = semi + 1;
      }
    }
    const std::wstring hoverKey = L"--test-hover-card=";
    if (const size_t hoverAt = std::wstring(line).find(hoverKey); hoverAt != std::wstring::npos) {
      const int card = _wtoi(std::wstring(line).c_str() + hoverAt + hoverKey.size());
      store_.Log(L"Style grid: " + settingsWindow_.DebugHoverPagerCard(card));
    }
    const std::wstring wheelKey = L"--test-scroll-wheel=";
    if (const size_t wheelAt = std::wstring(line).find(wheelKey); wheelAt != std::wstring::npos) {
      const std::wstring spec = std::wstring(line).c_str() + wheelAt + wheelKey.size();
      int v[3] = {600, 400, 0};
      int found = 0;
      size_t from = 0;
      while (found < 3 && from <= spec.size()) {
        const size_t comma = spec.find(L',', from);
        v[found++] = _wtoi(spec.substr(from, comma == std::wstring::npos ? std::wstring::npos
                                                                       : comma - from).c_str());
        if (comma == std::wstring::npos) break;
        from = comma + 1;
      }
      if (found == 3) store_.Log(L"Test: " + settingsWindow_.DebugWheel(v[0], v[1], v[2]));
    }
    if (std::wstring(line).find(L"--dump-page") != std::wstring::npos) {
      store_.Log(settingsWindow_.DebugDumpPage());
    }
    const std::wstring shotKey = L"--snapshot=";
    if (const size_t shotAt = std::wstring(line).find(shotKey); shotAt != std::wstring::npos) {
      const std::wstring path = std::wstring(line).substr(shotAt + shotKey.size());
      store_.Log(settingsWindow_.DebugSnapshot(path));
    }
  }
  if (GetCommandLineW() != nullptr &&
      std::wstring(GetCommandLineW()).find(L"--test-min-settings") != std::wstring::npos) {
    // --test-min-settings: what the user does by hand - minimize the settings window, wait a beat
    // (so the preview's roll-up timer runs), then press the taskbar icon, which arrives as
    // kShowMessage -> ToggleLauncherAtPoint. The settings window must be back, not minimized.
    HWND s = settingsWindow_.Hwnd();
    ShowWindow(s, SW_MINIMIZE);
    const ULONGLONG until = GetTickCount64() + 300;
    while (GetTickCount64() < until) {
      MSG pending{};
      while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        TranslateMessage(&pending);
        DispatchMessageW(&pending);
      }
      Sleep(10);
    }
    store_.Log(L"Restore test: minimized - iconic " + std::to_wstring(IsIconic(s) ? 1 : 0) +
               L", visible " + std::to_wstring(IsWindowVisible(s) ? 1 : 0) + L", preview open " +
               std::to_wstring(launcher_.IsOpen() ? 1 : 0) + L", foreground " +
               std::to_wstring(GetForegroundWindow() == s ? 1 : 0) + L".");
    ToggleLauncherAtPoint(CursorPosition());
    store_.Log(L"Restore test: after the icon click - iconic " +
               std::to_wstring(IsIconic(s) ? 1 : 0) + L", visible " +
               std::to_wstring(IsWindowVisible(s) ? 1 : 0) + L", foreground " +
               std::to_wstring(GetForegroundWindow() == s ? 1 : 0) + L".");
  }
  if (GetCommandLineW() != nullptr &&
      std::wstring(GetCommandLineW()).find(L"--test-preview-click") != std::wstring::npos) {
    // --test-preview-click: the settings window is open with its corner preview showing; the press
    // on the taskbar icon arrives as ToggleFromTaskbarClick. The preview must stay in its corner.
    const HWND s = settingsWindow_.Hwnd();
    {
      // A harness that starts the process hidden eats the first SW_SHOW: show for real, then let
      // the settings window's own activation bring the preview in.
      if (!IsWindowVisible(s)) ShowWindow(s, SW_SHOW);
      const ULONGLONG warm = GetTickCount64() + 250;
      while (GetTickCount64() < warm) {
        MSG pending{};
        while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE) != FALSE) {
          TranslateMessage(&pending);
          DispatchMessageW(&pending);
        }
        Sleep(10);
      }
    }
    BeginSettingsPreview();   // what the settings window's own activation does in the real flow
    {
      const ULONGLONG settle = GetTickCount64() + 200;
      while (GetTickCount64() < settle) {
        MSG pending{};
        while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE) != FALSE) {
          TranslateMessage(&pending);
          DispatchMessageW(&pending);
        }
        Sleep(10);
      }
    }
    store_.Log(L"Preview click: before - settings foreground " +
               std::to_wstring(GetForegroundWindow() == s ? 1 : 0) + L", preview open " +
               std::to_wstring(launcher_.IsOpen() ? 1 : 0) + L", corner " +
               std::to_wstring(launcher_.IsCornerAnchored() ? 1 : 0) + L", rect " + PreviewRect() + L".");
    ToggleFromTaskbarClick(CursorPosition());
    const ULONGLONG until = GetTickCount64() + 250;
    while (GetTickCount64() < until) {
      MSG pending{};
      while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        TranslateMessage(&pending);
        DispatchMessageW(&pending);
      }
      Sleep(10);
    }
    store_.Log(L"Preview click: after - settings foreground " +
               std::to_wstring(GetForegroundWindow() == s ? 1 : 0) + L", preview open " +
               std::to_wstring(launcher_.IsOpen() ? 1 : 0) + L", corner " +
               std::to_wstring(launcher_.IsCornerAnchored() ? 1 : 0) + L", rect " + PreviewRect() + L".");
  }
  store_.Log(std::wstring(L"Settings: opened - visible ") +
             (settingsWindow_.IsVisible() ? L"yes" : L"no") + L", foreground " +
             (GetForegroundWindow() == settingsWindow_.Hwnd() ? L"yes" : L"no"));
}

std::wstring Application::PreviewRect() const {
  const HWND hwnd = launcher_.Hwnd();
  if (hwnd == nullptr) return L"no window";
  RECT rect{};
  if (!GetWindowRect(hwnd, &rect)) return L"no rect";
  return std::to_wstring(rect.left) + L"," + std::to_wstring(rect.top) + L" " +
         std::to_wstring(rect.right) + L"," + std::to_wstring(rect.bottom) + L" (" +
         std::to_wstring(rect.right - rect.left) + L"x" + std::to_wstring(rect.bottom - rect.top) +
         L")";
}

void Application::ForceSettingsForeground() {
  HWND target = settingsWindow_.Hwnd();
  if (target == nullptr) return;
  // A minimized window cannot take the foreground: bring it back first, whatever path led here.
  if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
  const HWND foreground = GetForegroundWindow();
  const DWORD foregroundThread = foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
  const DWORD targetThread = GetWindowThreadProcessId(target, nullptr);
  const DWORD thisThread = GetCurrentThreadId();
  const bool attachedForeground =
      foregroundThread != 0 && foregroundThread != thisThread &&
      AttachThreadInput(thisThread, foregroundThread, TRUE) != FALSE;
  const bool attachedTarget = targetThread != 0 && targetThread != thisThread &&
                              AttachThreadInput(thisThread, targetThread, TRUE) != FALSE;
  BringWindowToTop(target);
  const BOOL settingsForeground = SetForegroundWindow(target);
  SetActiveWindow(target);
  LogForeground(L"settings window", settingsForeground);
  if (attachedTarget) AttachThreadInput(thisThread, targetThread, FALSE);
  if (attachedForeground) AttachThreadInput(thisThread, foregroundThread, FALSE);
  if (GetForegroundWindow() != target) {
    // Windows refused: flash the taskbar button so the window is not silently lost behind things.
    FLASHWINFO flash{sizeof(flash), target, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 400};
    FlashWindowEx(&flash);
  }
}

void Application::UpdateTileVisibility() {
  if (shuttingDown_) return;
  if (!settings_.showFloatingTile) {
    tile_.Hide();
    // A full-screen app hides the shutter by itself - unless the user asked for it by clicking the
    // taskbar icon, which has to work over anything.
    if (fullscreen_ && launcher_.IsOpen() && !userOpenedShutter_) CloseLauncher(false);
    return;
  }
  if (fullscreen_) {
    if (launcher_.IsOpen() && !userOpenedShutter_) CloseLauncher(false);
    tile_.Hide();
  } else {
    tile_.Show();
    tile_.Repaint();
  }
}

std::wstring Application::StatsText() const {
  PROCESS_MEMORY_COUNTERS_EX counters{};
  counters.cb = sizeof(counters);
  GetProcessMemoryInfo(GetCurrentProcess(),
                       reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters));
  wchar_t buffer[512];
  std::swprintf(buffer, 512,
                L"Private bytes: %.1f MB\nWorking set: %.1f MB\nGDI objects: %u\nUSER objects: %u\n"
                L"Launcher entries: %llu\nCached icons: %llu",
                static_cast<double>(counters.PrivateUsage) / (1024.0 * 1024.0),
                static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0),
                GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS),
                GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS),
                static_cast<unsigned long long>(apps_.Size()),
                static_cast<unsigned long long>(icons_.Count()));
  return buffer;
}

void Application::Exit() {
  shuttingDown_ = true;
  std::wstring error;
  store_.SaveWindowState(static_cast<int>(monitor_.Edge()), tile_.IsVisible(), &error);
  store_.SaveSettings(settings_, &error);
  DestroyWindow(messageWindow_);
  messageWindow_ = nullptr;
  PostQuitMessage(0);
}

LRESULT CALLBACK Application::MessageWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    return DefWindowProcW(hwnd, message, wParam, lParam);
  }
  auto* self = reinterpret_cast<Application*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self == nullptr) return DefWindowProcW(hwnd, message, wParam, lParam);
  self->messageWindow_ = hwnd;
  return self->HandleMessage(message, wParam, lParam);
}

LRESULT Application::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
  if (taskbarCreatedMessage_ != 0 && message == taskbarCreatedMessage_) {
    // Explorer restarted: the taskbar moved back to the bottom and our tile may have
    // been left behind. Re-anchor and make sure it is visible again.
    Reposition();
    RepositionIconOverlay();
    if (!fullscreen_) tile_.Show();
    return 0;
  }

  switch (message) {
    case WM_INPUT:
      HandleRawMouse(lParam);
      return 0;
    case WM_TIMER:
      if (wParam == kAccentDriftTimerId) {
        UpdateAccentDrift();
        return 0;
      }
      if (wParam == kPreviewFocusTimerId) {
        KillTimer(messageWindow_, kPreviewFocusTimerId);
        if (!settingsWindow_.IsVisible()) {
          FinishPreview();
          return 0;
        }
        const HWND front = GetForegroundWindow();
        DWORD owner = 0;
        if (front != nullptr) GetWindowThreadProcessId(front, &owner);
        if (owner == GetCurrentProcessId()) return 0;   // still working in our own windows
        FinishPreview();
        return 0;
      }
      if (wParam == kSaveSettingsTimerId) {
        // One writer for the settings file: the delayed save also has to pull entries off screens
        // that no longer exist, otherwise an app whose screen was just removed stays invisible until
        // the window closes (the save timer used to write the file without ever clamping).
        FlushPendingSettings();
        return 0;
      }
      if (wParam == kDragWatchTimerId) {
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
          KillTimer(messageWindow_, kDragWatchTimerId);
          return 0;
        }
        if (!launcher_.IsOpen()) {
          const POINT point = CursorPosition();
          if (IsPointOverOwnTaskbarButton(point, false)) {
            store_.Log(L"Drop: a dragged item is over the icon, opening the shutter.");
            launcher_.SetPassiveOpen(true);
            OpenLauncherAtPoint(point);
            KillTimer(messageWindow_, kDragWatchTimerId);
          }
        }
        return 0;
      }
      if (wParam == kOverlayFollowTimerId) {
        // The bottom-right placement is a preview for the settings window. If that window is no
        // longer in front, the shutter goes back to its icon instead of floating in the corner.
        // A click on the preview itself takes the foreground for the shutter, so the preview must
        // survive its own activation - otherwise switching screens in the preview dismisses it.
        const HWND front = GetForegroundWindow();
        const bool settingsInFront =
            settingsWindow_.IsVisible() &&
            (front == settingsWindow_.Hwnd() || front == launcher_.Hwnd());
        if (launcher_.IsOpen() && launcher_.IsCornerAnchored() && !settingsInFront) {
          launcher_.SetPreviewMode(false);
          POINT button{};
          if (FindTaskbarButtonCenter(L"TaskTile.Launcher", &button)) {
            launcher_.ShowAtTaskbarPoint(button, monitor_, false);
          } else {
            CloseLauncher(false);
          }
          store_.Log(L"Preview: settings closed, the shutter returned to its icon.");
        }
        // Re-read where the button is once a second, but only while the shutter is closed - and in
        // the background: a synchronous UI Automation query here froze the UI thread for a tenth of
        // a second every second, which is exactly when the busy cursor appeared over the icon.
        if (!launcher_.IsOpen() && overlayWindow_ != nullptr) {
          // Only when the overlay has been pushed behind something: then our idea of where the
          // button is has gone stale and one query is worth it.
          RECT current{};
          if (GetWindowRect(overlayWindow_, &current) != FALSE) {
            const POINT centre{(current.left + current.right) / 2, (current.top + current.bottom) / 2};
            if (WindowFromPoint(centre) != overlayWindow_) MaybeRefreshButtonRect();
          }
        }
        // The taskbar re-lays its buttons whenever an app opens or closes; the overlay has to
        // follow the icon or the drags land next to it.
        RepositionIconOverlay();
        return 0;
      }
      break;
    case WM_HOTKEY:
      if (static_cast<int>(wParam) == kHotkeyId) ToggleLauncher();
      if (static_cast<int>(wParam) == kSettingsHotkeyId) ShowSettingsWindow();
      return 0;
    case kShowMessage: {
      // The shell forwards a click on our button as an activation request. That click has already
      // been handled from the raw press, so the echo is ignored - but only while the press really
      // was on our own button, and only for a moment. A later, deliberate click is a new press and
      // always gets through, which is why this rule keys off the gesture rather than the close time.
      const ULONGLONG now = GetTickCount64();
      // A click on our taskbar button reaches us twice: as a raw press (which is what actually
      // toggles) and as this activation request, because the pinned icon is "TaskTile.exe --show".
      // Two owners for one click is what made the first click after a click on empty taskbar space
      // do nothing: whichever of the two came last undid the other. Raw input is the single owner
      // of mouse clicks now - this path only serves launches that came from somewhere else
      // (Start menu, jump list, desktop shortcut, a second instance).
      POINT cursor = CursorPosition();
      RECT icon{};
      const bool haveIcon = GetTaskbarButtonRectCached(&icon, 30000);
      if (rawInputRegistered_ && haveIcon && PtInRect(&icon, cursor)) {
        store_.Log(L"Click: activation ignored, the raw press owns this click.");
        return 0;
      }
      const bool wasClosed = !launcher_.IsOpen();
      store_.Log(std::wstring(L"Click: activation from the shell, shutter is ") +
                 (wasClosed ? L"closed (opening)" : L"open (ignored)"));
      if (!wasClosed) return 0;
      shellOpenTick_ = now;
      ToggleLauncherAtPoint(cursor);
      return 0;
    }
    case kAddMessage:
      ShowAddDialog();
      return 0;

    case kPinManagerMessage: {
      settingsWindow_.Show(settings_);
      ForceSettingsForeground();
      std::wstring detail;
      const bool done = PinViaManagerInProcess(&detail);
      store_.Log(std::wstring(L"Taskbar pin (in process): ") + (done ? L"pinned" : L"not pinned") +
                 L" - " + detail);
      return 0;
    }
    case kPinMessage: {
      std::wstring detail;
      const bool pinnedNow = PinTaskbar(&detail);
      store_.Log(std::wstring(L"Taskbar pin (on demand): ") +
                 (pinnedNow ? L"pinned" : L"not pinned") + L" - " + detail);
      return 0;
    }
    case kBrokenFlagsMessage:
      RefreshLauncherItems();
      return 0;
    case kSettingsMessage:
      store_.Log(L"Settings: requested by another launch.");
      ShowSettingsWindow();
      store_.Log(L"Settings: visible after the request: " +
                 std::to_wstring(settingsWindow_.IsVisible() ? 1 : 0));
      return 0;
    case kQuitMessage:
      Exit();
      return 0;
    case WM_SETTINGCHANGE: {
      const wchar_t* area = reinterpret_cast<const wchar_t*>(lParam);
      if (area != nullptr && _wcsicmp(area, L"ImmersiveColorSet") == 0) {
        Theme::Instance().ApplySettings(settings_);
        launcher_.InvalidateIcons();
        tile_.Repaint();
        Reposition();
      }
      return 0;
    }
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
      Reposition();
      RepositionIconOverlay();
      return 0;
    case WM_THEMECHANGED:
      Theme::Instance().Refresh();
      tile_.Repaint();
      launcher_.Repaint();
      return 0;
    case WM_QUERYENDSESSION:
      store_.SaveSettings(settings_, nullptr);
      return TRUE;
    case WM_ENDSESSION:
      if (wParam != 0) {
        std::wstring error;
        store_.SaveSettings(settings_, &error);
      }
      return 0;
    case WM_COMMAND:
      return 0;
    default:
      break;
  }
  (void)wParam;
  return DefWindowProcW(messageWindow_, message, wParam, lParam);
}

}  // namespace tt
