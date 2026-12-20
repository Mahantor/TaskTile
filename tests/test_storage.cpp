// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "TestHarness.h"

#include "common/Util.h"
#include "core/AppEntry.h"
#include "core/Settings.h"
#include "storage/DataStore.h"

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

using namespace tt;
namespace fs = std::filesystem;

namespace {

fs::path MakeTempDir(const char* tag) {
  static int counter = 0;
  const fs::path base = fs::temp_directory_path() / ("tasktile-test-" + std::to_string(GetCurrentProcessId()) +
                                                    "-" + tag + "-" + std::to_string(++counter));
  std::error_code ec;
  fs::remove_all(base, ec);
  fs::create_directories(base, ec);
  return base;
}

size_t CountBackups(const DataStore& store, const std::wstring& stem) {
  size_t count = 0;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(store.DataDir() / L"Backups", ec)) {
    if (entry.path().filename().wstring().rfind(stem + L"-", 0) == 0) ++count;
  }
  return count;
}

AppEntry Entry(const wchar_t* target) {
  AppEntry e;
  e.target = target;
  e.kind = L"exe";
  return e;
}

}  // namespace

TEST(DataStoreCreatesPortableLayout) {
  const fs::path root = MakeTempDir("layout");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));
  CHECK(error.empty());
  CHECK(store.IsReady());
  for (const wchar_t* dir : {L"Data", L"Data\\Settings", L"Data\\Apps", L"Data\\Icons", L"Data\\Logs",
                             L"Data\\Backups"}) {
    CHECK(fs::exists(root / dir));
  }
  CHECK(!fs::exists(root / L"Data" / L".write-probe"));
  fs::remove_all(root);
}

TEST(DataStoreFailsLoudlyWhenBaseIsNotADirectory) {
  const fs::path root = MakeTempDir("notdir");
  const fs::path file = root / L"plain-file";
  {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CloseHandle(h);
  }
  DataStore store;
  std::wstring error;
  CHECK(!store.InitAt(file, &error));
  CHECK(!error.empty());
  CHECK(!store.IsReady());
  fs::remove_all(root);
}

TEST(DataStoreSettingsRoundTrip) {
  const fs::path root = MakeTempDir("settings");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));

  Settings settings = SettingsDefaults();
  settings.theme = L"Dark";
  settings.launcherWidth = 333;
  settings.offsetY = -14;
  CHECK(store.SaveSettings(settings, &error));
  CHECK(error.empty());
  CHECK(fs::exists(store.SettingsFile()));

  const Settings loaded = store.LoadSettings();
  CHECK(SettingsEquals(loaded, settings));
  fs::remove_all(root);
}

TEST(DataStoreKeepsBoundedBackups) {
  const fs::path root = MakeTempDir("backup");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));

  Settings settings = SettingsDefaults();
  for (int i = 0; i < 9; ++i) {
    settings.offsetX = i;
    CHECK(store.SaveSettings(settings, &error));
    Sleep(20);  // backup names carry a 1s timestamp granularity
  }
  const size_t backups = CountBackups(store, L"settings");
  CHECK(backups <= 5u);
  CHECK(backups >= 1u);
  fs::remove_all(root);
}

TEST(DataStoreRecoversFromCorruptSettingsUsingBackup) {
  const fs::path root = MakeTempDir("corrupt");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));

  Settings first = SettingsDefaults();
  first.theme = L"Dark";
  first.tileWidth = 60;
  CHECK(store.SaveSettings(first, &error));

  Settings second = first;
  second.tileWidth = 72;
  CHECK(store.SaveSettings(second, &error));  // backs up `first`

  {
    HANDLE h = CreateFileW(store.SettingsFile().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0,
                           nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    const char junk[] = "{ broken";
    DWORD written = 0;
    WriteFile(h, junk, sizeof(junk) - 1, &written, nullptr);
    CloseHandle(h);
  }

  const Settings recovered = store.LoadSettings();
  CHECK(!store.LastLoadWarning().empty());
  CHECK_EQ(recovered.tileWidth, 60);  // the backed-up value, not the damaged one
  CHECK_EQ(recovered.theme, std::wstring(L"Dark"));

  // The damaged file must be preserved for inspection.
  size_t corruptCopies = 0;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(store.DataDir() / L"Backups", ec)) {
    if (entry.path().filename().wstring().rfind(L"corrupt-settings-", 0) == 0) ++corruptCopies;
  }
  CHECK_EQ(corruptCopies, 1u);
  fs::remove_all(root);
}

TEST(DataStoreAppsRoundTripAndMissingFileIsEmpty) {
  const fs::path root = MakeTempDir("apps");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));

  CHECK(store.LoadApps(nullptr).Empty());

  AppList list;
  CHECK(list.Add(Entry(L"C:\\Apps\\one.exe"), &error));
  CHECK(list.Add(Entry(L"C:\\Apps\\two.exe"), &error));
  list.Items()[1].arguments = L"--profile work";
  CHECK(store.SaveApps(list, &error));

  std::vector<std::wstring> warnings;
  const AppList loaded = store.LoadApps(&warnings);
  CHECK(warnings.empty());
  CHECK_EQ(loaded.Size(), 2u);
  CHECK_EQ(loaded.Items()[1].arguments, std::wstring(L"--profile work"));
  CHECK_EQ(loaded.Items()[0].name, std::wstring(L"one"));
  fs::remove_all(root);
}

TEST(ScreensPersistOnEntriesAndSettings) {
  const fs::path root = MakeTempDir("screens");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));

  AppList list;
  CHECK(list.Add(Entry(L"C:\\Apps\\one.exe"), &error));
  CHECK(list.Add(Entry(L"C:\\Apps\\two.exe"), &error));
  list.Items()[1].page = 2;
  CHECK(store.SaveApps(list, &error));
  const AppList loaded = store.LoadApps(nullptr);
  CHECK_EQ(loaded.Size(), 2u);
  CHECK_EQ(loaded.Items()[0].page, 0);
  CHECK_EQ(loaded.Items()[1].page, 2);

  Settings settings;
  settings.launcherPageCount = 4;
  settings.launcherPage = 3;
  settings.keepLastPage = false;
  CHECK(store.SaveSettings(settings, &error));
  const Settings back = store.LoadSettings();
  CHECK_EQ(back.launcherPageCount, 4);
  CHECK_EQ(back.launcherPage, 3);
  CHECK(!back.keepLastPage);
  fs::remove_all(root);
}

TEST(DataStoreReportsWriteFailures) {
  const fs::path root = MakeTempDir("writefail");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));
  // Writing "into" an existing directory must fail, not silently succeed.
  CHECK(!store.WriteTextAtomic(root / L"Data", "data", &error));
  CHECK(!error.empty());
  fs::remove_all(root);
}

TEST(DataStoreWindowStateRoundTrip) {
  const fs::path root = MakeTempDir("windowstate");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));
  CHECK(store.SaveWindowState(1, false, &error));
  int edge = 99;
  bool visible = true;
  store.ReadWindowState(&edge, &visible);
  CHECK_EQ(edge, 1);
  CHECK(!visible);
  fs::remove_all(root);
}

TEST(DataStoreLogRotatesAndAppends) {
  const fs::path root = MakeTempDir("logs");
  DataStore store;
  std::wstring error;
  CHECK(store.InitAt(root, &error));
  store.Log(L"first line");
  store.Log(L"second line");
  std::string text;
  CHECK(store.ReadText(store.LogFile(), &text));
  CHECK(text.find("first line") != std::string::npos);
  CHECK(text.find("second line") != std::string::npos);
  fs::remove_all(root);
}

TEST(Utf8ConversionRoundTrips) {
  const std::wstring original = L"Caf\u00e9 \u4e2d\u6587 \u0633\u0644\u0627\u0645";
  const std::string utf8 = Narrow(original);
  CHECK(!utf8.empty());
  CHECK_EQ(Widen(utf8), original);
}

TEST(ScaleRespectsDpi) {
  CHECK_EQ(Scale(52, 96), 52);
  CHECK_EQ(Scale(52, 144), 78);
  CHECK_EQ(Scale(52, 192), 104);
}
