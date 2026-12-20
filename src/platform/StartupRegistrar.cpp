// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/StartupRegistrar.h"

#include "common/Util.h"

#include <windows.h>

#include <filesystem>

namespace tt {
namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kValueName[] = L"TaskTile";

// Strips the quotes and arguments a Run value may contain.
std::wstring ExtractExecutable(const std::wstring& commandLine) {
  std::wstring s = commandLine;
  while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.erase(s.begin());
  if (s.empty()) return s;
  if (s.front() == L'"') {
    const size_t end = s.find(L'"', 1);
    if (end != std::wstring::npos) return s.substr(1, end - 1);
    return s.substr(1);
  }
  size_t space = s.find(L' ');
  if (space == std::wstring::npos) space = s.find(L'\t');
  return space == std::wstring::npos ? s : s.substr(0, space);
}

}  // namespace

bool StartupRegistrar::Enable(const std::wstring& exePath, std::wstring* error) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                      nullptr) != ERROR_SUCCESS) {
    if (error) *error = L"Cannot open the Windows startup registry key: " + LastWinError();
    return false;
  }
  // --startup keeps the app silent when Windows launches it at sign-in; the pinned shortcut
  // uses --show instead so a click opens the shutter.
  const std::wstring command = L"\"" + exePath + L"\" --startup";
  const LSTATUS status =
      RegSetValueExW(key, kValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                     static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
  RegCloseKey(key);
  if (status != ERROR_SUCCESS) {
    if (error) {
      *error = L"Cannot register TaskTile to start with Windows: " +
               FormatWinError(static_cast<long>(status));
    }
    return false;
  }
  return true;
}

bool StartupRegistrar::Disable(std::wstring* error) {
  HKEY key = nullptr;
  const LSTATUS open = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key);
  if (open == ERROR_FILE_NOT_FOUND) return true;
  if (open != ERROR_SUCCESS) {
    if (error) *error = L"Cannot open the startup registry key: " + LastWinError();
    return false;
  }
  const LSTATUS status = RegDeleteValueW(key, kValueName);
  RegCloseKey(key);
  if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
    if (error) {
      *error = L"Cannot remove the startup registration: " +
               FormatWinError(static_cast<long>(status));
    }
    return false;
  }
  return true;
}

bool StartupRegistrar::Query(std::wstring* registeredPath) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
    return false;
  }
  wchar_t buffer[2048]{};
  DWORD size = sizeof(buffer);
  DWORD type = 0;
  const LSTATUS status = RegQueryValueExW(key, kValueName, nullptr, &type,
                                          reinterpret_cast<LPBYTE>(buffer), &size);
  RegCloseKey(key);
  if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
  if (registeredPath) *registeredPath = buffer;
  return true;
}

bool StartupRegistrar::PointsTo(const std::wstring& exePath) {
  std::wstring registered;
  if (!Query(&registered)) return false;
  const std::wstring registeredExe = ExtractExecutable(registered);
  if (registeredExe.empty()) return false;
  const std::filesystem::path a = std::filesystem::weakly_canonical(registeredExe);
  const std::filesystem::path b = std::filesystem::weakly_canonical(exePath);
  return ToLower(a.wstring()) == ToLower(b.wstring());
}

}  // namespace tt
