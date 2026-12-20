// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Portable storage rooted next to the executable: Data/{Settings,Apps,Icons,Logs,Backups}.
#pragma once

#include "core/AppEntry.h"
#include "core/Settings.h"

#include <filesystem>
#include <string>
#include <vector>

namespace tt {

class DataStore {
 public:
  // Resolves the Data directory from the running executable's own path.
  bool Init(std::wstring* error);
  // Explicit root (used by tests and by the app once the exe path is known).
  bool InitAt(const std::filesystem::path& baseDir, std::wstring* error);

  bool IsReady() const { return ready_; }
  const std::wstring& LastError() const { return lastError_; }
  const std::filesystem::path& BaseDir() const { return baseDir_; }
  std::filesystem::path DataDir() const { return dataDir_; }
  std::filesystem::path SettingsFile() const { return settingsDir_ / L"settings.json"; }
  std::filesystem::path AppsFile() const { return appsDir_ / L"apps.json"; }
  std::filesystem::path WindowStateFile() const { return settingsDir_ / L"window-state.json"; }
  std::filesystem::path LogFile() const { return logsDir_ / L"tasktile.log"; }

  Settings LoadSettings();
  bool SaveSettings(const Settings& settings, std::wstring* error);

  AppList LoadApps(std::vector<std::wstring>* warnings);
  bool SaveApps(const AppList& list, std::wstring* error);

  bool SaveWindowState(int taskbarEdge, bool tileVisible, std::wstring* error);
  void ReadWindowState(int* taskbarEdge, bool* tileVisible) const;

  void Log(std::wstring_view message);
  // Last non-fatal problem encountered while loading (shown once to the user).
  const std::wstring& LastLoadWarning() const { return lastLoadWarning_; }
  void ClearLoadWarning() { lastLoadWarning_.clear(); }

  bool WriteTextAtomic(const std::filesystem::path& file, std::string_view utf8, std::wstring* error);
  bool ReadText(const std::filesystem::path& file, std::string* out) const;

 private:
  bool CreateLayout(std::wstring* error);
  bool BackupExisting(const std::filesystem::path& file, const std::wstring& stem);
  std::filesystem::path NewestBackup(const std::wstring& stem) const;

  std::filesystem::path baseDir_;
  std::filesystem::path dataDir_;
  std::filesystem::path settingsDir_;
  std::filesystem::path appsDir_;
  std::filesystem::path iconsDir_;
  std::filesystem::path logsDir_;
  std::filesystem::path backupsDir_;
  bool ready_ = false;
  std::wstring lastError_;
  std::wstring lastLoadWarning_;
};

}  // namespace tt
