// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/ShellLaunch.h"

#include "common/Util.h"

#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>

namespace tt {
namespace {

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

#define TT_RETURN_IF_FAILED(expr)                 \
  do {                                            \
    const HRESULT hr_ = (expr);                   \
    if (FAILED(hr_)) return info;                 \
  } while (false)

LaunchOutcome RunShell(const AppEntry& entry, const wchar_t* verb) {
  LaunchOutcome outcome;
  if (entry.target.empty()) {
    outcome.message = L"This launcher entry has no target path.";
    return outcome;
  }
  // A folder opens in Explorer with the plain "open" verb; there is nothing to elevate.
  if (entry.kind == L"dir" && verb != nullptr && wcscmp(verb, L"runas") == 0) verb = L"open";

  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  info.lpVerb = verb;
  info.lpFile = entry.target.c_str();
  // Shortcut (.lnk) and internet shortcut (.url) files carry their own arguments;
  // re-applying extra parameters would change their behaviour.
  if (entry.kind == L"exe" && !entry.arguments.empty()) info.lpParameters = entry.arguments.c_str();
  if (!entry.workingDir.empty()) info.lpDirectory = entry.workingDir.c_str();
  info.nShow = SW_SHOWNORMAL;

  if (ShellExecuteExW(&info)) {
    outcome.ok = true;
    if (info.hProcess != nullptr) CloseHandle(info.hProcess);
    return outcome;
  }

  outcome.error = GetLastError();
  if (outcome.error == ERROR_CANCELLED) {
    outcome.message = L"Administrator permission was declined.";
  } else if (outcome.error == ERROR_FILE_NOT_FOUND) {
    outcome.message = L"The target file could not be found:\n" + entry.target;
  } else {
    outcome.message = L"Windows could not start this item.\n\n" + entry.target + L"\n\n" +
                      FormatWinError(static_cast<long>(outcome.error));
  }
  return outcome;
}

}  // namespace

LaunchOutcome ShellLaunch::Run(const AppEntry& entry, bool asAdministrator) {
  return RunShell(entry, asAdministrator ? L"runas" : L"open");
}

LaunchOutcome ShellLaunch::RevealInExplorer(const AppEntry& entry) {
  LaunchOutcome outcome;
  fs::path target(entry.target);
  if (target.empty()) {
    outcome.message = L"This launcher entry has no target path.";
    return outcome;
  }
  const bool isDirectory = fs::is_directory(target);
  fs::path folder = isDirectory ? target : target.parent_path();
  if (folder.empty()) folder = L"C:\\";

  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  info.lpVerb = L"open";
  info.lpFile = L"explorer.exe";
  std::wstring params = isDirectory ? L"\"" + folder.wstring() + L"\""
                                    : L"/select,\"" + target.wstring() + L"\"";
  info.lpParameters = params.c_str();
  info.nShow = SW_SHOWNORMAL;
  if (ShellExecuteExW(&info)) {
    outcome.ok = true;
    if (info.hProcess != nullptr) CloseHandle(info.hProcess);
  } else {
    outcome.error = GetLastError();
    outcome.message = L"Could not open File Explorer.\n\n" +
                      FormatWinError(static_cast<long>(outcome.error));
  }
  return outcome;
}

ShortcutInfo ShellLaunch::ReadShortcut(const std::wstring& lnkPath) {
  ShortcutInfo info;

  ComPtr<IShellLinkW> link;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
    return info;
  }
  ComPtr<IPersistFile> persist;
  TT_RETURN_IF_FAILED(link.As(&persist));
  TT_RETURN_IF_FAILED(persist->Load(lnkPath.c_str(), STGM_READ));

  wchar_t buffer[32768]{};
  WIN32_FIND_DATAW findData{};
  if (SUCCEEDED(link->GetPath(buffer, ARRAYSIZE(buffer), &findData, SLGP_RAWPATH))) {
    info.target = buffer;
  }
  buffer[0] = L'\0';
  if (SUCCEEDED(link->GetArguments(buffer, ARRAYSIZE(buffer)))) info.arguments = buffer;
  buffer[0] = L'\0';
  if (SUCCEEDED(link->GetWorkingDirectory(buffer, ARRAYSIZE(buffer)))) info.workingDir = buffer;
  buffer[0] = L'\0';
  if (SUCCEEDED(link->GetDescription(buffer, ARRAYSIZE(buffer)))) info.description = buffer;

  wchar_t iconBuffer[32768]{};
  int iconIndex = 0;
  if (SUCCEEDED(link->GetIconLocation(iconBuffer, ARRAYSIZE(iconBuffer), &iconIndex))) {
    info.iconPath = iconBuffer;
    info.iconIndex = iconIndex;
  }
  info.resolved = true;
  return info;
}

bool ShellLaunch::TargetExists(const AppEntry& entry) {
  if (entry.target.empty()) return false;
  if (!PathExists(fs::path(entry.target))) return false;
  if (entry.kind == L"lnk") {
    const ShortcutInfo info = ReadShortcut(entry.target);
    // A shortcut with no resolvable target (e.g. a UWP app) is not "broken" as long
    // as the .lnk itself exists and the shell can launch it.
    if (!info.target.empty() && !PathExists(fs::path(info.target))) return false;
  }
  return true;
}

}  // namespace tt
