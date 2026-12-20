// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "TestHarness.h"

#include "common/Util.h"
#include "core/AppEntry.h"

#include <string>

using namespace tt;

namespace {

AppEntry MakeEntry(const wchar_t* target, const wchar_t* args = L"") {
  AppEntry e;
  e.target = target;
  e.arguments = args;
  e.kind = KindFromPath(std::filesystem::path(target));
  return e;
}

}  // namespace

TEST(AppListAddAssignsIdentityAndName) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\Apps\\Notepad++\\notepad++.exe"), &error));
  CHECK(error.empty());
  CHECK_EQ(list.Size(), 1u);
  const AppEntry& e = list.Items().front();
  CHECK(!e.id.empty());
  CHECK_EQ(e.name, std::wstring(L"notepad++"));
  CHECK_EQ(e.kind, std::wstring(L"exe"));
}

TEST(AppListRejectsDuplicatesIgnoringCase) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\Apps\\Tool\\tool.exe"), &error));
  CHECK(!list.Add(MakeEntry(L"c:\\apps\\tool\\TOOL.EXE"), &error));
  CHECK(!error.empty());
  CHECK_EQ(list.Size(), 1u);
}

TEST(AppListTreatsSameExeWithDifferentArgumentsAsDistinct) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\Apps\\tool.exe", L"--safe"), &error));
  CHECK(list.Add(MakeEntry(L"C:\\Apps\\tool.exe", L"--turbo"), &error));
  CHECK_EQ(list.Size(), 2u);
}

TEST(AppListDuplicateDetectionNormalisesPaths) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\Apps\\tool.exe"), &error));
  CHECK(!list.Add(MakeEntry(L"\"C:\\Apps\\tool.exe\""), &error));
  CHECK(!list.Add(MakeEntry(L"\\\\?\\C:\\Apps\\tool.exe"), &error));
  CHECK(!list.Add(MakeEntry(L"C:/Apps/tool.exe"), &error));
}

TEST(AppListRenameRejectsEmptyAndTrims) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\Apps\\tool.exe"), &error));
  const std::wstring id = list.Items().front().id;
  CHECK(!list.Rename(id, L"   "));
  CHECK(list.Rename(id, L"  My Tool  "));
  CHECK_EQ(list.Find(id)->name, std::wstring(L"My Tool"));
  CHECK(!list.Rename(L"missing-id", L"nope"));
}

TEST(AppListMoveIndexReordersAndKeepsEntries) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\a.exe"), &error));
  CHECK(list.Add(MakeEntry(L"C:\\b.exe"), &error));
  CHECK(list.Add(MakeEntry(L"C:\\c.exe"), &error));
  CHECK(list.MoveIndex(2, 0));
  CHECK_EQ(list.Items()[0].target, std::wstring(L"C:\\c.exe"));
  CHECK_EQ(list.Items()[1].target, std::wstring(L"C:\\a.exe"));
  CHECK_EQ(list.Items()[2].target, std::wstring(L"C:\\b.exe"));
  CHECK(!list.MoveIndex(5, 0));
  CHECK(!list.MoveIndex(0, 0));
}

TEST(AppListMoveBeforeHandlesBothDirections) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\a.exe"), &error));
  CHECK(list.Add(MakeEntry(L"C:\\b.exe"), &error));
  CHECK(list.Add(MakeEntry(L"C:\\c.exe"), &error));
  const std::wstring a = list.Items()[0].id;
  const std::wstring b = list.Items()[1].id;
  const std::wstring c = list.Items()[2].id;

  CHECK(list.MoveBefore(c, a));  // backwards move: c,a,b
  CHECK_EQ(list.Items()[0].target, std::wstring(L"C:\\c.exe"));
  CHECK(list.MoveBefore(b, c));  // forwards move: b,c,a
  CHECK_EQ(list.Items()[0].target, std::wstring(L"C:\\b.exe"));
  CHECK_EQ(list.Items()[1].target, std::wstring(L"C:\\c.exe"));
  CHECK_EQ(list.Items()[2].target, std::wstring(L"C:\\a.exe"));

  CHECK(!list.MoveBefore(a, a));   // no-op
  CHECK(!list.MoveBefore(c, a));   // c is already immediately before a
  CHECK(!list.MoveBefore(L"nope", a));
}

TEST(AppListRemoveDoesNotTouchOtherEntries) {
  AppList list;
  std::wstring error;
  CHECK(list.Add(MakeEntry(L"C:\\a.exe"), &error));
  CHECK(list.Add(MakeEntry(L"C:\\b.exe"), &error));
  const std::wstring first = list.Items()[0].id;
  CHECK(list.Remove(first));
  CHECK_EQ(list.Size(), 1u);
  CHECK_EQ(list.Items().front().target, std::wstring(L"C:\\b.exe"));
  CHECK(!list.Remove(first));
}

TEST(PathValidationAcceptsOnlyShellTargets) {
  CHECK(IsSupportedPath(std::filesystem::path(L"C:\\x\\app.exe")));
  CHECK(IsSupportedPath(std::filesystem::path(L"C:\\x\\app.LNK")));
  CHECK(IsSupportedPath(std::filesystem::path(L"C:\\x\\site.url")));
  CHECK(!IsSupportedPath(std::filesystem::path(L"C:\\x\\notes.txt")));
  CHECK(!IsSupportedPath(std::filesystem::path(L"C:\\x\\app")));
  CHECK_EQ(KindFromPath(std::filesystem::path(L"C:\\x\\a.lnk")), std::wstring(L"lnk"));
}

TEST(PathValidationAcceptsFoldersAndNamesThemWhole) {
  std::error_code ec;
  const auto dir = std::filesystem::temp_directory_path(ec) / L"TaskTile.Test Folder v1.2";
  std::filesystem::create_directories(dir, ec);
  CHECK(IsSupportedPath(dir));
  CHECK_EQ(KindFromPath(dir), std::wstring(L"dir"));
  // A folder keeps its whole name: stem() would have cut it at the dot.
  CHECK_EQ(DisplayNameFromFile(dir), std::wstring(L"TaskTile.Test Folder v1.2"));
  CHECK(!IsSupportedPath(dir / L"missing.txt"));
  std::filesystem::remove_all(dir, ec);
}

TEST(DisplayNameStripsExtensionAndShortcutSuffix) {
  CHECK_EQ(DisplayNameFromFile(std::filesystem::path(L"C:\\x\\Visual Studio Code.lnk")),
           std::wstring(L"Visual Studio Code"));
  CHECK_EQ(DisplayNameFromFile(std::filesystem::path(L"C:\\x\\Game - Shortcut.lnk")),
           std::wstring(L"Game"));
  CHECK_EQ(DisplayNameFromFile(std::filesystem::path(L"C:\\x\\tool.exe")), std::wstring(L"tool"));
}

TEST(CacheKeyIsCaseInsensitive) {
  AppEntry a = MakeEntry(L"C:\\Apps\\Tool.EXE");
  AppEntry b = MakeEntry(L"c:\\apps\\tool.exe");
  CHECK_EQ(a.CacheKey(), b.CacheKey());
  b.iconPath = L"C:\\icons\\tool.ico";
  CHECK(a.CacheKey() != b.CacheKey());
}

TEST(MovePageCarriesAWholeScreenAndSlidesTheRest) {
  AppList list;
  std::wstring error;
  for (const wchar_t* name : {L"A1", L"A2", L"B1", L"C1"}) {
    AppEntry entry;
    entry.id = name;
    entry.name = name;
    entry.target = std::wstring(L"C:\\") + name + L".exe";
    CHECK(list.Add(entry, &error));
  }
  list.Items()[0].page = 0;
  list.Items()[1].page = 0;
  list.Items()[2].page = 1;
  list.Items()[3].page = 2;
  // Screen 3 to slot 1: it takes the place, the screens it passed slide down one.
  CHECK(list.MovePage(2, 0));
  CHECK_EQ(list.Items()[0].page, 1);
  CHECK_EQ(list.Items()[1].page, 1);
  CHECK_EQ(list.Items()[2].page, 2);
  CHECK_EQ(list.Items()[3].page, 0);
  // And back again, the other way round.
  CHECK(list.MovePage(0, 2));
  CHECK_EQ(list.Items()[0].page, 0);
  CHECK_EQ(list.Items()[2].page, 1);
  CHECK_EQ(list.Items()[3].page, 2);
  // Dropping a bead on its own slot is not a change.
  CHECK(!list.MovePage(1, 1));
}
