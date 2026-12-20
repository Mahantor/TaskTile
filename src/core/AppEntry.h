// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Application entries and the ordered list shown by the launcher.
#pragma once

#include <string>
#include <vector>

namespace tt {

struct AppEntry {
  std::wstring id;          // stable GUID string
  std::wstring name;        // display name
  std::wstring kind;        // "exe" | "lnk" | "url" | "dir"
  std::wstring target;      // path handed to the shell (exe / lnk / url / folder)
  std::wstring arguments;   // launch arguments (exe shortcuts)
  std::wstring workingDir;  // working directory ("" = shell default)
  std::wstring sourcePath;  // original dropped file
  std::wstring iconPath;    // optional icon override (exe/dll/ico)
  int iconIndex = 0;
  // Which shutter screen this entry lives on (0-based). Screens are independent lists, so an entry
  // belongs to exactly one of them.
  int page = 0;

  std::wstring EffectiveIconPath() const { return iconPath.empty() ? target : iconPath; }
  // Key for the icon cache: lower-cased icon source plus index.
  std::wstring CacheKey() const;
  bool IsEmpty() const { return id.empty() && target.empty(); }
};

class AppList {
 public:
  const std::vector<AppEntry>& Items() const { return items_; }
  std::vector<AppEntry>& Items() { return items_; }
  bool Empty() const { return items_.empty(); }
  size_t Size() const { return items_.size(); }

  // Adds an entry, assigning id/name/kind when missing. Rejects duplicates.
  bool Add(AppEntry entry, std::wstring* error);
  bool Remove(const std::wstring& id);
  bool Rename(const std::wstring& id, const std::wstring& newName);
  bool SetIcon(const std::wstring& id, const std::wstring& iconPath, int iconIndex);
  bool MoveIndex(size_t from, size_t to);
  // Reorders whole screens: the screen at `from` takes `to`'s place and the screens between
  // slide over by one. Entries keep their order inside their screen.
  bool MovePage(int from, int to);
  bool MoveBefore(const std::wstring& movingId, const std::wstring& beforeId);

  AppEntry* Find(const std::wstring& id);
  const AppEntry* Find(const std::wstring& id) const;
  int IndexOf(const std::wstring& id) const;
  bool IsDuplicate(const AppEntry& candidate) const;

  void Clear() { items_.clear(); }

 private:
  std::vector<AppEntry> items_;
};

// Where `page` ends up when the screen at `from` is carried to `to`.
int PageAfterMove(int page, int from, int to);

// Path normalisation used for duplicate detection (lower-case, no \\?\ prefix,
// no trailing separators, no surrounding quotes).
std::wstring NormalizePath(const std::wstring& path);
// Same clean-up but preserving the original casing, for storing a usable path.
std::wstring CleanPath(const std::wstring& path);
bool SameLaunchTarget(const AppEntry& a, const AppEntry& b);

}  // namespace tt
