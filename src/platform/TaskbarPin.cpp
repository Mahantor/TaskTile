// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/TaskbarPin.h"

#include "common/Util.h"

#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>
#include <vector>

namespace tt {
namespace {

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

constexpr wchar_t kAppUserModelId[] = L"TaskTile.Launcher";

std::wstring KnownFolderPath(REFKNOWNFOLDERID id) {
  wchar_t* path = nullptr;
  if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &path)) || path == nullptr) return {};
  std::wstring result(path);
  CoTaskMemFree(path);
  return result;
}

// A shortcut the user pinned by hand ("pin as a link", the Start menu) carries no AppUserModel.ID,
// so the shell treats it as a different application from the running process and shows a second
// taskbar button next to it. Stamping our id onto every shortcut that points at this exe makes them
// one application: one icon, and no extra one appearing when it is clicked.
bool StampAppUserModelId(const std::wstring& linkPath, const std::wstring& exePath) {
  ComPtr<IShellLinkW> link;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
    return false;
  }
  ComPtr<IPersistFile> file;
  if (FAILED(link.As(&file)) || FAILED(file->Load(linkPath.c_str(), STGM_READWRITE))) return false;

  wchar_t target[MAX_PATH]{};
  if (FAILED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) return false;
  // Only shortcuts that already point at this very executable are touched. Rewriting somebody's pin
  // to another copy sounds helpful, but the shell keeps its own record of each pin: a shortcut that
  // changes underneath it is simply dropped, and the pinned icon disappears on the next exit.
  if (_wcsicmp(target, exePath.c_str()) != 0) return false;

  ComPtr<IPropertyStore> store;
  if (FAILED(link.As(&store))) return false;
  PROPVARIANT existing;
  PropVariantInit(&existing);
  bool idIsRight = false;
  if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &existing))) {
    if (existing.vt == VT_LPWSTR && existing.pwszVal != nullptr &&
        wcscmp(existing.pwszVal, kAppUserModelId) == 0) {
      idIsRight = true;
    }
  }
  PropVariantClear(&existing);
  if (idIsRight) return false;

  PROPVARIANT value;
  if (FAILED(InitPropVariantFromString(kAppUserModelId, &value))) return false;
  store->SetValue(PKEY_AppUserModel_ID, value);
  PropVariantClear(&value);
  store->Commit();
  if (FAILED(file->Save(linkPath.c_str(), TRUE))) return false;
  // Tell the shell the folder changed so it re-reads the shortcut instead of using its cache.
  fs::path folder = fs::path(linkPath).parent_path();
  SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW | SHCNF_FLUSH, folder.c_str(), nullptr);
  return true;
}

// Windows keeps its own record of every pinned item and drops one whose shortcut changes
// underneath it. This is what used to happen: the Start Menu shortcut was rewritten on every launch
// (new timestamp, new file), and the pin disappeared on the next exit. So the file is only written
// when it actually differs.
bool ShortcutMatches(const std::wstring& linkPath, const std::wstring& exePath,
                     const std::wstring& arguments) {
  ComPtr<IShellLinkW> link;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
    return false;
  }
  ComPtr<IPersistFile> file;
  if (FAILED(link.As(&file)) || FAILED(file->Load(linkPath.c_str(), STGM_READ))) return false;

  wchar_t target[MAX_PATH]{};
  if (FAILED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) return false;
  if (_wcsicmp(target, exePath.c_str()) != 0) return false;

  wchar_t args[1024]{};
  if (FAILED(link->GetArguments(args, 1024))) return false;
  if (_wcsicmp(args, arguments.c_str()) != 0) return false;

  ComPtr<IPropertyStore> store;
  PROPVARIANT id;
  PropVariantInit(&id);
  bool idOk = false;
  if (SUCCEEDED(link.As(&store)) && SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &id))) {
    idOk = id.vt == VT_LPWSTR && id.pwszVal != nullptr &&
           wcscmp(id.pwszVal, kAppUserModelId) == 0;
  }
  PropVariantClear(&id);
  return idOk;
}

bool WriteShortcut(const std::wstring& linkPath, const std::wstring& exePath,
                   const std::wstring& arguments, const std::wstring& description,
                   std::wstring* error) {
  ComPtr<IShellLinkW> link;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
    if (error) *error = L"Cannot create the shell link object.";
    return false;
  }
  link->SetPath(exePath.c_str());
  link->SetWorkingDirectory(fs::path(exePath).parent_path().wstring().c_str());
  link->SetIconLocation(exePath.c_str(), 0);
  if (!description.empty()) link->SetDescription(description.c_str());
  if (!arguments.empty()) link->SetArguments(arguments.c_str());

  // AppUserModel.ID is what lets the taskbar treat the shortcut as one application and group
  // jump-list tasks under it (instead of under the raw executable path).
  ComPtr<IPropertyStore> store;
  if (SUCCEEDED(link.As(&store))) {
    PROPVARIANT value;
    if (SUCCEEDED(InitPropVariantFromString(kAppUserModelId, &value))) {
      store->SetValue(PKEY_AppUserModel_ID, value);
      PropVariantClear(&value);
      store->Commit();
    }
  }

  ComPtr<IPersistFile> file;
  if (FAILED(link.As(&file)) || FAILED(file->Save(linkPath.c_str(), TRUE))) {
    if (error) *error = L"Cannot write \"" + linkPath + L"\": " + LastWinError();
    return false;
  }
  return true;
}


// True when the shell's own pin list mentions our shortcut, even if the file itself is missing.
bool ListedInTaskband() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband", 0,
                    KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD type = 0;
  DWORD size = 0;
  bool listed = false;
  if (RegQueryValueExW(key, L"FavoritesResolve", nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
      size > 0) {
    std::vector<unsigned char> bytes(size);
    if (RegQueryValueExW(key, L"FavoritesResolve", nullptr, &type, bytes.data(), &size) ==
        ERROR_SUCCESS) {
      const wchar_t* text = reinterpret_cast<const wchar_t*>(bytes.data());
      const size_t count = size / sizeof(wchar_t);
      std::wstring current;
      for (size_t i = 0; i < count; ++i) {
        if (text[i] == L'\0') {
          if (current.empty()) break;
          if (current.find(L"TaskTile.lnk") != std::wstring::npos) listed = true;
          current.clear();
        } else {
          current.push_back(text[i]);
        }
      }
    }
  }
  RegCloseKey(key);
  return listed;
}

}  // namespace

std::wstring TaskbarPin::ShortcutPath() {
  const std::wstring programs = KnownFolderPath(FOLDERID_Programs);
  if (programs.empty()) return {};
  return programs + L"\\TaskTile.lnk";
}

bool TaskbarPin::EnsureShortcut(std::wstring* shortcutPath, std::wstring* error) {
  const std::wstring path = ShortcutPath();
  if (path.empty()) {
    if (error) *error = L"Cannot resolve the Start Menu folder.";
    return false;
  }
  const std::wstring exe = ExePath().wstring();
  if (ShortcutMatches(path, exe, L"--show")) {
    // Leave the file untouched: rewriting it would make the shell forget a pin that points at it.
    if (shortcutPath != nullptr) *shortcutPath = path;
    return true;
  }
  const bool ok = WriteShortcut(path, exe, L"--show", L"TaskTile launcher", error);
  if (ok && shortcutPath != nullptr) *shortcutPath = path;
  return ok;
}

bool TaskbarPin::WriteShortcutTo(const std::wstring& path, std::wstring* error) {
  return WriteShortcut(path, ExePath().wstring(), L"--show", L"TaskTile launcher", error);
}

bool TaskbarPin::IsPinnedToTaskbar() {
  // A shortcut file on its own is not a pin: it appears in that folder for other reasons too. The
  // shell's own list is what decides.
  if (!ListedInTaskband()) return false;
  const std::wstring appData = KnownFolderPath(FOLDERID_RoamingAppData);
  if (appData.empty()) return false;
  const fs::path pinDir = fs::path(appData) / L"Microsoft" / L"Internet Explorer" /
                          L"Quick Launch" / L"User Pinned" / L"TaskBar";
  std::error_code ec;
  if (!fs::is_directory(pinDir, ec)) return false;

  const std::wstring ourExe = ToLower(fs::weakly_canonical(ExePath()).wstring());
  for (const auto& entry : fs::directory_iterator(pinDir, ec)) {
    if (entry.path().extension() != L".lnk") continue;
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link)))) {
      continue;
    }
    ComPtr<IPersistFile> file;
    if (FAILED(link.As(&file)) || FAILED(file->Load(entry.path().c_str(), STGM_READ))) continue;
    wchar_t target[32768]{};
    WIN32_FIND_DATAW data{};
    if (FAILED(link->GetPath(target, ARRAYSIZE(target), &data, SLGP_RAWPATH))) continue;
    if (target[0] == L'\0') continue;
    const fs::path resolved(target);
    std::error_code canonEc;
    const std::wstring candidate = ToLower(fs::weakly_canonical(resolved, canonEc).wstring());
    if (!canonEc && candidate == ourExe) return true;
  }
  return false;
}

bool TaskbarPin::TryPinWithShellVerb(const std::wstring& shortcutPath) {
  if (shortcutPath.empty()) return false;
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
  info.lpVerb = L"taskbarpin";  // the shell's own "Pin to taskbar"
  info.lpFile = shortcutPath.c_str();
  info.nShow = SW_SHOWNORMAL;
  return ShellExecuteExW(&info) != FALSE;
}

bool TaskbarPin::AttemptPin(std::wstring* detail) {
  std::wstring error;
  std::wstring shortcut;
  if (!EnsureShortcut(&shortcut, &error)) {
    if (detail) *detail = error;
    return false;
  }
  if (IsPinnedToTaskbar()) {
    if (detail) *detail = L"already pinned";
    return true;
  }
  const bool accepted = TryPinWithShellVerb(shortcut);
  // The shell answers asynchronously (it shows its own UI); give it a moment before believing it.
  // Four short polls are enough: a pin that appears at all appears immediately.
  for (int attempt = 0; attempt < 4; ++attempt) {
    Sleep(80);
    if (IsPinnedToTaskbar()) {
      if (detail) *detail = L"pinned";
      return true;
    }
  }
  if (detail) {
    *detail = accepted ? L"the shell accepted the request but the icon did not appear"
                       : L"Windows refused the programmatic pin";
  }
  return false;
}

bool TaskbarPin::RevealShortcut(std::wstring* error) {
  std::wstring path;
  if (!EnsureShortcut(&path, error)) return false;
  const std::wstring params = L"/select,\"" + path + L"\"";
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  info.lpVerb = L"open";
  info.lpFile = L"explorer.exe";
  info.lpParameters = params.c_str();
  info.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExW(&info)) {
    if (error) *error = L"Cannot open File Explorer: " + LastWinError();
    return false;
  }
  if (info.hProcess != nullptr) CloseHandle(info.hProcess);
  return true;
}

int TaskbarPin::RepairShortcutAppIds(const std::wstring& exePath) {
  std::vector<std::wstring> folders;
  const std::wstring pinned =
      KnownFolderPath(FOLDERID_UserPinned) + L"\\TaskBar";
  if (fs::exists(pinned)) folders.push_back(pinned);
  const std::wstring desktop = KnownFolderPath(FOLDERID_Desktop);
  if (!desktop.empty()) folders.push_back(desktop);
  const std::wstring programs = KnownFolderPath(FOLDERID_Programs);
  if (!programs.empty()) folders.push_back(programs);

  int repaired = 0;
  std::error_code ec;
  for (const std::wstring& folder : folders) {
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
      if (ec) break;
      if (!entry.is_regular_file(ec) || entry.path().extension() != L".lnk") continue;
      if (StampAppUserModelId(entry.path().wstring(), exePath)) ++repaired;
    }
  }
  return repaired;
}

bool TaskbarPin::AddJumpListTasks(const std::wstring& exePath) {
  ComPtr<ICustomDestinationList> list;
  if (FAILED(CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&list)))) {
    return false;
  }
  UINT maxSlots = 0;
  ComPtr<IObjectArray> removed;
  if (FAILED(list->BeginList(&maxSlots, IID_PPV_ARGS(&removed)))) return false;

  ComPtr<IObjectCollection> tasks;
  if (FAILED(CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&tasks)))) {
    return false;
  }

  struct TaskSpec {
    const wchar_t* arguments;
    const wchar_t* title;
  };
  const TaskSpec specs[] = {
      {L"--add", L"Add applications..."},
      {L"--settings", L"Settings..."},
      {L"--quit", L"Exit TaskTile"},
  };

  for (const auto& spec : specs) {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link)))) {
      continue;
    }
    link->SetPath(exePath.c_str());
    link->SetArguments(spec.arguments);
    link->SetIconLocation(exePath.c_str(), 0);
    link->SetDescription(spec.title);
    tasks->AddObject(link.Get());
  }

  if (FAILED(list->AddUserTasks(tasks.Get()))) return false;
  return SUCCEEDED(list->CommitList());
}

}  // namespace tt
