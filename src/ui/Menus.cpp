// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "ui/Menus.h"

#include "common/Util.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wrl/client.h>

#include <string>

namespace tt {
namespace {

constexpr wchar_t kPromptClass[] = L"TaskTile.Prompt";
constexpr int kPromptEditId = 100;
constexpr int kPromptOkId = 101;
constexpr int kPromptCancelId = 102;

std::wstring g_promptResult;
bool g_promptAccepted = false;

LRESULT CALLBACK PromptProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_CREATE: {
      const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
      const auto* initial = static_cast<const std::wstring*>(create->lpCreateParams);
      const UINT dpi = DpiForWindowSafe(hwnd);
      const int pad = Scale(14, dpi);
      const int editHeight = Scale(28, dpi);
      const int buttonWidth = Scale(78, dpi);
      const int buttonHeight = Scale(28, dpi);
      RECT client{};
      GetClientRect(hwnd, &client);

      HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initial ? initial->c_str() : L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, pad, pad,
                                  client.right - pad * 2, editHeight, hwnd,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPromptEditId)),
                                  nullptr, nullptr);
      SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),
                   TRUE);
      SendMessageW(edit, EM_SETSEL, 0, -1);
      SetFocus(edit);
      CreateWindowExW(0, L"BUTTON", L"OK",
                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                      client.right - pad - buttonWidth * 2 - Scale(8, dpi),
                      client.bottom - pad - buttonHeight, buttonWidth, buttonHeight, hwnd,
                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPromptOkId)), nullptr, nullptr);
      CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                      client.right - pad - buttonWidth, client.bottom - pad - buttonHeight,
                      buttonWidth, buttonHeight, hwnd,
                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPromptCancelId)), nullptr,
                      nullptr);
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == kPromptOkId) {
        wchar_t buffer[512]{};
        GetDlgItemTextW(hwnd, kPromptEditId, buffer, ARRAYSIZE(buffer));
        g_promptResult = buffer;
        g_promptAccepted = true;
        DestroyWindow(hwnd);
      } else if (id == kPromptCancelId) {
        DestroyWindow(hwnd);
      }
      return 0;
    }
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DPICHANGED:
      SetWindowPos(hwnd, nullptr, 0, 0, Scale(420, HIWORD(wParam)), Scale(150, HIWORD(wParam)),
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      SetBkColor(dc, GetSysColor(COLOR_WINDOW));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

void RegisterPromptClass(HINSTANCE instance) {
  static bool registered = false;
  if (registered) return;
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = PromptProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  wc.lpszClassName = kPromptClass;
  RegisterClassExW(&wc);
  registered = true;
}

namespace {

// Menus only stay up while their owner is the foreground window, and a WS_EX_NOACTIVATE panel can
// never become foreground: TrackPopupMenuEx on it returned None within a frame, which read as "the
// + button does nothing". A throwaway zero-size popup that is allowed to activate plays the owner
// for the duration of the menu and is destroyed right after.
HWND CreateMenuOwner(HWND owner) {
  static constexpr wchar_t kClass[] = L"TaskTile.MenuOwner";
  static bool registered = false;
  HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(owner, GWLP_HINSTANCE));
  if (!registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    registered = true;
  }
  POINT cursor{};
  GetCursorPos(&cursor);
  return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, L"", WS_POPUP, cursor.x,
                         cursor.y, 0, 0, owner, nullptr, instance, nullptr);
}

}  // namespace

UINT ShowNativeMenu(HWND owner, POINT point, HMENU menu) {
  const HWND previous = GetForegroundWindow();
  const DWORD previousThread = previous != nullptr ? GetWindowThreadProcessId(previous, nullptr) : 0;
  const DWORD thisThread = GetCurrentThreadId();
  const bool attached = previousThread != 0 && previousThread != thisThread &&
                        AttachThreadInput(thisThread, previousThread, TRUE) != FALSE;
  const HWND menuOwner = CreateMenuOwner(owner);
  const HWND target = menuOwner != nullptr ? menuOwner : owner;
  ShowWindow(target, SW_SHOWNA);
  if (SetForegroundWindow(target) == FALSE) {
    // Still refused: a synthetic Alt tap is the long-standing way to satisfy the rule that only
    // the receiver of the last input event may hand out the foreground.
    keybd_event(VK_MENU, 0, 0, 0);
    SetForegroundWindow(target);
    keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
  }
  const UINT command = static_cast<UINT>(TrackPopupMenuEx(
      menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, point.x, point.y, target,
      nullptr));
  if (menuOwner != nullptr) {
    PostMessageW(menuOwner, WM_NULL, 0, 0);
    DestroyWindow(menuOwner);
  } else {
    PostMessageW(owner, WM_NULL, 0, 0);
  }
  if (attached) AttachThreadInput(thisThread, previousThread, FALSE);
  return command;
}

}  // namespace

void Menus::EnableDarkModeIfPossible() {
  // Undocumented but stable uxtheme ordinal used by many Win32 apps to get dark menus.
  HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
  if (uxtheme == nullptr) uxtheme = LoadLibraryW(L"uxtheme.dll");
  if (uxtheme == nullptr) return;
  using SetPreferredAppModeFn = int(WINAPI*)(int);
  using FlushMenuThemesFn = void(WINAPI*)();
  auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
  auto flush = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
  if (setMode != nullptr) setMode(2 /*AllowDark*/);
  if (flush != nullptr) flush();
}

MenuCommand Menus::ShowEntryMenu(HWND owner, POINT point, const AppEntry& entry) {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) return MenuCommand::None;
  const bool missing = !PathExists(std::filesystem::path(entry.target));

  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::Open), L"Open");
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::OpenAsAdministrator),
              L"Open as administrator");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  if (missing) {
    AppendMenuW(menu, MF_STRING | MF_GRAYED, static_cast<UINT_PTR>(MenuCommand::OpenFileLocation),
                L"Open file location");
  } else {
    AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::OpenFileLocation),
                L"Open file location");
  }
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::Rename), L"Rename...");
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::ChangeIcon), L"Change icon...");
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::RefreshIcon), L"Refresh icon");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::RemoveFromLauncher),
              L"Remove from launcher");

  const UINT chosen = ShowNativeMenu(owner, point, menu);
  DestroyMenu(menu);
  return static_cast<MenuCommand>(chosen);
}

MenuCommand Menus::ShowTileMenu(HWND owner, POINT point, bool hasApplications) {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) return MenuCommand::None;
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::AddApplication),
              L"Add application...");
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::AddFolder),
              L"Add folder...");
  AppendMenuW(menu, MF_STRING | (hasApplications ? 0u : MF_GRAYED),
              static_cast<UINT_PTR>(MenuCommand::RefreshIcons), L"Refresh icons");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::OpenSettings), L"Settings...");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::ExitTaskTile), L"Exit TaskTile");

  const UINT chosen = ShowNativeMenu(owner, point, menu);
  DestroyMenu(menu);
  return static_cast<MenuCommand>(chosen);
}

MenuCommand Menus::ShowAddMenu(HWND owner, POINT point) {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) return MenuCommand::None;
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::AddApplication),
              L"Application or shortcut...");
  AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(MenuCommand::AddFolder), L"Folder...");
  const UINT chosen = ShowNativeMenu(owner, point, menu);
  DestroyMenu(menu);
  return static_cast<MenuCommand>(chosen);
}

MenuCommand Menus::ShowLauncherMenu(HWND owner, POINT point, bool hasApplications) {
  return ShowTileMenu(owner, point, hasApplications);
}

namespace dialogs {

bool PromptForText(HWND owner, const std::wstring& title, const std::wstring& initial,
                   std::wstring* result) {
  HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(owner, GWLP_HINSTANCE));
  RegisterPromptClass(instance);
  g_promptResult.clear();
  g_promptAccepted = false;

  const UINT dpi = DpiForWindowSafe(owner);
  const int width = Scale(420, dpi);
  const int height = Scale(150, dpi);
  RECT ownerRect{};
  GetWindowRect(owner, &ownerRect);
  const int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
  const int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;

  std::wstring initialCopy = initial;
  HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, kPromptClass, title.c_str(),
                              WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, width, height, owner,
                              nullptr, instance, &initialCopy);
  if (hwnd == nullptr) return false;
  EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);

  MSG msg{};
  while (IsWindow(hwnd)) {
    const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
    if (got == 0 || got == -1) break;
    if (msg.message == WM_KEYDOWN &&
        (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
      if (msg.wParam == VK_RETURN) {
        SendMessageW(hwnd, WM_COMMAND, kPromptOkId, 0);
        continue;
      }
      if (msg.wParam == VK_ESCAPE) {
        SendMessageW(hwnd, WM_COMMAND, kPromptCancelId, 0);
        continue;
      }
    }
    if (IsDialogMessageW(hwnd, &msg)) continue;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  EnableWindow(owner, TRUE);
  SetForegroundWindow(owner);
  if (g_promptAccepted && result != nullptr) *result = g_promptResult;
  return g_promptAccepted;
}

bool PickIconFile(HWND owner, std::wstring* path) {
  wchar_t buffer[MAX_PATH]{};
  OPENFILENAMEW info{};
  info.lStructSize = sizeof(info);
  info.hwndOwner = owner;
  info.lpstrFilter = L"Icons and programs\0*.exe;*.dll;*.ico\0All files\0*.*\0\0";
  info.lpstrFile = buffer;
  info.nMaxFile = ARRAYSIZE(buffer);
  info.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
  info.lpstrTitle = L"Choose an icon source";
  if (!GetOpenFileNameW(&info)) return false;
  if (path != nullptr) *path = buffer;
  return true;
}

bool PickApplicationFiles(HWND owner, std::vector<std::wstring>* paths) {
  // OFN_ALLOWMULTISELECT returns a double-null terminated list: directory then names.
  std::vector<wchar_t> buffer(64 * 1024, L'\0');
  OPENFILENAMEW info{};
  info.lStructSize = sizeof(info);
  info.hwndOwner = owner;
  info.lpstrFilter =
      L"Applications (*.exe;*.lnk;*.url)\0*.exe;*.lnk;*.url\0All files\0*.*\0\0";
  info.lpstrFile = buffer.data();
  info.nMaxFile = static_cast<DWORD>(buffer.size());
  info.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER |
               OFN_ALLOWMULTISELECT;
  info.lpstrTitle = L"Add applications to TaskTile";
  if (!GetOpenFileNameW(&info)) return false;

  std::vector<std::wstring> result;
  const wchar_t* cursor = buffer.data();
  const std::wstring directory = cursor;
  cursor += directory.size() + 1;
  if (*cursor == L'\0') {
    result.push_back(directory);  // single selection: the field already holds a full path
  } else {
    while (*cursor != L'\0') {
      const std::wstring name = cursor;
      cursor += name.size() + 1;
      result.push_back(directory + L"\\" + name);
    }
  }
  if (paths != nullptr) *paths = std::move(result);
  return true;
}

bool PickFolderPaths(HWND owner, std::vector<std::wstring>* paths) {
  using Microsoft::WRL::ComPtr;
  ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&dialog))) ||
      dialog == nullptr) {
    return false;
  }
  DWORD options = 0;
  if (SUCCEEDED(dialog->GetOptions(&options))) {
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM |
                       FOS_PATHMUSTEXIST);
  }
  dialog->SetTitle(L"Add folders to TaskTile");
  if (FAILED(dialog->Show(owner))) return false;

  ComPtr<IShellItemArray> results;
  if (FAILED(dialog->GetResults(&results)) || results == nullptr) return false;
  DWORD count = 0;
  results->GetCount(&count);
  std::vector<std::wstring> out;
  for (DWORD i = 0; i < count; ++i) {
    ComPtr<IShellItem> item;
    if (FAILED(results->GetItemAt(i, &item)) || item == nullptr) continue;
    PWSTR name = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name != nullptr) {
      out.emplace_back(name);
      CoTaskMemFree(name);
    }
  }
  if (out.empty()) return false;
  if (paths != nullptr) *paths = std::move(out);
  return true;
}

bool PickAccentColor(HWND owner, unsigned* rgb) {
  static COLORREF customColors[16]{};
  CHOOSECOLORW info{};
  info.lStructSize = sizeof(info);
  info.hwndOwner = owner;
  info.rgbResult = ColorRefFromRgb(*rgb);
  info.lpCustColors = customColors;
  info.Flags = CC_FULLOPEN | CC_RGBINIT;
  if (!ChooseColorW(&info)) return false;
  *rgb = RgbFromColorRef(info.rgbResult);
  return true;
}

void ShowInfo(HWND owner, const std::wstring& title, const std::wstring& message) {
  MessageBoxW(owner, message.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
}

void ShowError(HWND owner, const std::wstring& title, const std::wstring& message) {
  MessageBoxW(owner, message.c_str(), title.c_str(), MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}

}  // namespace dialogs

}  // namespace tt
