// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "storage/DataStore.h"

#include "common/Util.h"
#include "storage/JsonApi.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <system_error>


namespace tt {
namespace fs = std::filesystem;

namespace {

bool WriteAllBytes(const fs::path& file, std::string_view data, std::wstring* error) {
  HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    if (error) *error = L"Cannot open \"" + file.wstring() + L"\" for writing: " + LastWinError();
    return false;
  }
  size_t written = 0;
  bool ok = true;
  while (written < data.size()) {
    DWORD chunk = 0;
    const DWORD toWrite = static_cast<DWORD>(std::min<size_t>(data.size() - written, 1u << 20));
    if (!WriteFile(handle, data.data() + written, toWrite, &chunk, nullptr) || chunk == 0) {
      if (error) *error = L"Cannot write \"" + file.wstring() + L"\": " + LastWinError();
      ok = false;
      break;
    }
    written += chunk;
  }
  if (ok && !FlushFileBuffers(handle)) {
    if (error) *error = L"Cannot flush \"" + file.wstring() + L"\": " + LastWinError();
    ok = false;
  }
  CloseHandle(handle);
  return ok;
}

bool FileSizeGreaterThan(const fs::path& file, uintmax_t limit) {
  std::error_code ec;
  const auto size = fs::file_size(file, ec);
  return !ec && size > limit;
}

}  // namespace

bool DataStore::Init(std::wstring* error) {
  const fs::path exeDir = ExeDir();
  if (exeDir.empty()) {
    if (error) *error = L"Cannot determine the executable directory.";
    return false;
  }
  return InitAt(exeDir, error);
}

bool DataStore::InitAt(const fs::path& baseDir, std::wstring* error) {
  baseDir_ = fs::absolute(baseDir);
  dataDir_ = baseDir_ / L"Data";
  settingsDir_ = dataDir_ / L"Settings";
  appsDir_ = dataDir_ / L"Apps";
  iconsDir_ = dataDir_ / L"Icons";
  logsDir_ = dataDir_ / L"Logs";
  backupsDir_ = dataDir_ / L"Backups";
  ready_ = false;
  lastError_.clear();

  if (!CreateLayout(error)) return false;

  // Prove the directory is writable rather than discovering it later, after the
  // user has already invested time configuring the app.
  const fs::path probe = dataDir_ / L".write-probe";
  std::wstring probeError;
  if (!WriteAllBytes(probe, "ok", &probeError)) {
    lastError_ = L"TaskTile cannot write to \"" + dataDir_.wstring() +
                 L"\".\n\n" + probeError +
                 L"\n\nMove the TaskTile folder to a location you can write to (for example your "
                 L"user folder) or fix the folder permissions. TaskTile will not redirect your data "
                 L"to another location.";
    if (error) *error = lastError_;
    return false;
  }
  DeleteFileW(probe.c_str());
  ready_ = true;
  return true;
}

bool DataStore::CreateLayout(std::wstring* error) {
  std::error_code ec;
  for (const fs::path& dir : {dataDir_, settingsDir_, appsDir_, iconsDir_, logsDir_, backupsDir_}) {
    ec.clear();
    fs::create_directories(dir, ec);
    if (ec) {
      lastError_ = L"Cannot create \"" + dir.wstring() + L"\": " + Widen(ec.message());
      if (error) *error = lastError_;
      return false;
    }
  }
  return true;
}

bool DataStore::ReadText(const fs::path& file, std::string* out) const {
  out->clear();
  HANDLE handle =
      CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0 || size.QuadPart > 32 * 1024 * 1024) {
    CloseHandle(handle);
    return false;
  }
  if (size.QuadPart == 0) {
    CloseHandle(handle);
    return true;
  }
  out->resize(static_cast<size_t>(size.QuadPart));
  size_t read = 0;
  bool ok = true;
  while (read < out->size()) {
    DWORD chunk = 0;
    const DWORD toRead = static_cast<DWORD>(std::min<size_t>(out->size() - read, 1u << 20));
    if (!ReadFile(handle, out->data() + read, toRead, &chunk, nullptr) || chunk == 0) {
      ok = false;
      break;
    }
    read += chunk;
  }
  CloseHandle(handle);
  if (ok) out->resize(read);
  return ok;
}

bool DataStore::WriteTextAtomic(const fs::path& file, std::string_view utf8, std::wstring* error) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  const fs::path tmp = file.wstring() + L".tmp";
  if (!WriteAllBytes(tmp, utf8, error)) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  // ReplaceFile keeps the original intact if anything fails midway.
  if (!ReplaceFileW(file.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr,
                    nullptr)) {
    const DWORD replaceError = GetLastError();
    if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      if (error) {
        *error = L"Cannot replace \"" + file.wstring() + L"\": " +
                 FormatWinError(replaceError) + L" / " + LastWinError();
      }
      DeleteFileW(tmp.c_str());
      return false;
    }
  }
  return true;
}

bool DataStore::BackupExisting(const fs::path& file, const std::wstring& stem) {
  std::error_code ec;
  if (!fs::exists(file, ec)) return true;
  const fs::path target = backupsDir_ / (stem + L"-" + TimestampForFile() + L".json");
  fs::copy_file(file, target, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    Log(L"Backup failed for " + file.wstring() + L": " + Widen(ec.message()));
    return false;
  }
  // Keep the newest five backups per file stem.
  std::vector<fs::path> backups;
  for (const auto& entry : fs::directory_iterator(backupsDir_, ec)) {
    const std::wstring name = entry.path().filename().wstring();
    if (name.rfind(stem + L"-", 0) == 0) backups.push_back(entry.path());
  }
  std::sort(backups.begin(), backups.end());
  while (backups.size() > 5) {
    fs::remove(backups.front(), ec);
    backups.erase(backups.begin());
  }
  return true;
}

fs::path DataStore::NewestBackup(const std::wstring& stem) const {
  std::error_code ec;
  std::vector<fs::path> backups;
  for (const auto& entry : fs::directory_iterator(backupsDir_, ec)) {
    const std::wstring name = entry.path().filename().wstring();
    if (name.rfind(stem + L"-", 0) == 0 && entry.path().extension() == L".json") {
      backups.push_back(entry.path());
    }
  }
  if (backups.empty()) return {};
  std::sort(backups.begin(), backups.end());
  return backups.back();
}

Settings DataStore::LoadSettings() {
  std::string text;
  if (!ReadText(SettingsFile(), &text)) {
    Settings defaults = SettingsDefaults();
    std::wstring error;
    if (!SaveSettings(defaults, &error)) Log(L"Initial settings save failed: " + error);
    return defaults;
  }
  std::wstring parseError;
  const Settings settings = SettingsFromJson(text, &parseError);
  if (parseError.empty()) return settings;

  lastLoadWarning_ = parseError;
  Log(L"settings.json could not be parsed: " + parseError);
  // Preserve the damaged file for inspection instead of overwriting it silently.
  const fs::path damaged = backupsDir_ / (L"corrupt-settings-" + TimestampForFile() + L".json");
  std::error_code ec;
  fs::copy_file(SettingsFile(), damaged, fs::copy_options::overwrite_existing, ec);

  const fs::path backup = NewestBackup(L"settings");
  if (!backup.empty() && ReadText(backup, &text)) {
    std::wstring backupError;
    const Settings restored = SettingsFromJson(text, &backupError);
    if (backupError.empty()) {
      lastLoadWarning_ += L" The most recent backup was restored.";
      Log(L"Restored settings from " + backup.filename().wstring());
      return restored;
    }
  }
  return SettingsDefaults();
}

bool DataStore::SaveSettings(const Settings& settings, std::wstring* error) {
  BackupExisting(SettingsFile(), L"settings");
  return WriteTextAtomic(SettingsFile(), SettingsToJson(settings), error);
}

AppList DataStore::LoadApps(std::vector<std::wstring>* warnings) {
  std::string text;
  if (!ReadText(AppsFile(), &text)) {
    AppList empty;
    return empty;
  }
  std::wstring parseError;
  AppList list = AppListFromJson(text, &parseError, warnings);
  if (!parseError.empty()) {
    lastLoadWarning_ = parseError;
    Log(L"apps.json could not be parsed: " + parseError);
    std::error_code ec;
    fs::copy_file(AppsFile(), backupsDir_ / (L"corrupt-apps-" + TimestampForFile() + L".json"),
                  fs::copy_options::overwrite_existing, ec);
  }
  return list;
}

bool DataStore::SaveApps(const AppList& list, std::wstring* error) {
  BackupExisting(AppsFile(), L"apps");
  return WriteTextAtomic(AppsFile(), AppListToJson(list), error);
}

bool DataStore::SaveWindowState(int taskbarEdge, bool tileVisible, std::wstring* error) {
  nlohmann::ordered_json root;
  root["schemaVersion"] = 1;
  root["taskbarEdge"] = taskbarEdge;
  root["tileVisible"] = tileVisible;
  return WriteTextAtomic(WindowStateFile(), root.dump(2), error);
}

void DataStore::ReadWindowState(int* taskbarEdge, bool* tileVisible) const {
  std::string text;
  *taskbarEdge = 0;
  *tileVisible = true;
  if (!ReadText(WindowStateFile(), &text)) return;
  const auto root = nlohmann::ordered_json::parse(text, nullptr, false);
  if (root.is_discarded() || !root.is_object()) return;
  const auto edge = root.find("taskbarEdge");
  if (edge != root.end() && edge->is_number_integer()) *taskbarEdge = edge->get<int>();
  const auto visible = root.find("tileVisible");
  if (visible != root.end() && visible->is_boolean()) *tileVisible = visible->get<bool>();
}

void DataStore::Log(std::wstring_view message) {
  if (!ready_) return;
  const fs::path file = LogFile();
  if (FileSizeGreaterThan(file, 256 * 1024)) {
    const fs::path old = logsDir_ / L"tasktile.log.1";
    DeleteFileW(old.c_str());
    MoveFileW(file.c_str(), old.c_str());
  }
  SYSTEMTIME st{};
  GetLocalTime(&st);
  wchar_t prefix[64];
  std::swprintf(prefix, 64, L"%04u-%02u-%02u %02u:%02u:%02u.%03u  ", st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
  std::string line = Narrow(std::wstring(prefix) + std::wstring(message) + L"\r\n");

  HANDLE handle = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(handle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
  CloseHandle(handle);
}

}  // namespace tt
