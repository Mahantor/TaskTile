// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "core/AppEntry.h"

#include "common/Util.h"

#include <algorithm>

namespace tt {
namespace {

std::wstring TrimCopy(const std::wstring& s) {
  size_t begin = 0;
  size_t end = s.size();
  while (begin < end && (s[begin] == L' ' || s[begin] == L'\t')) ++begin;
  while (end > begin && (s[end - 1] == L' ' || s[end - 1] == L'\t')) --end;
  return s.substr(begin, end - begin);
}

}  // namespace

std::wstring CleanPath(const std::wstring& path) {
  std::wstring s = TrimCopy(path);
  if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
    s = TrimCopy(s.substr(1, s.size() - 2));
  }
  if (s.rfind(L"\\\\?\\", 0) == 0) s = s.substr(4);
  if (s.rfind(L"\\??\\", 0) == 0) s = s.substr(4);
  while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
  std::replace(s.begin(), s.end(), L'/', L'\\');
  return s;
}

std::wstring NormalizePath(const std::wstring& path) { return ToLower(CleanPath(path)); }

std::wstring AppEntry::CacheKey() const {
  std::wstring key = ToLower(EffectiveIconPath());
  key += L"#";
  key += std::to_wstring(iconIndex);
  return key;
}

bool SameLaunchTarget(const AppEntry& a, const AppEntry& b) {
  if (a.kind != b.kind) return false;
  if (NormalizePath(a.target) != NormalizePath(b.target)) return false;
  // Same executable with different arguments is a legitimately different entry.
  return TrimCopy(ToLower(a.arguments)) == TrimCopy(ToLower(b.arguments));
}

bool AppList::IsDuplicate(const AppEntry& candidate) const {
  for (const auto& existing : items_) {
    if (SameLaunchTarget(existing, candidate)) return true;
  }
  return false;
}

bool AppList::Add(AppEntry entry, std::wstring* error) {
  entry.target = CleanPath(entry.target);
  if (entry.target.empty()) {
    if (error) *error = L"The dropped item has no target path.";
    return false;
  }
  if (!entry.workingDir.empty()) entry.workingDir = CleanPath(entry.workingDir);
  if (!entry.sourcePath.empty()) entry.sourcePath = CleanPath(entry.sourcePath);
  if (entry.id.empty()) entry.id = GuidString();
  if (entry.kind.empty()) entry.kind = KindFromPath(std::filesystem::path(entry.target));
  if (entry.name.empty()) entry.name = DisplayNameFromFile(std::filesystem::path(entry.target));

  if (IsDuplicate(entry)) {
    if (error) *error = L"\"" + entry.name + L"\" is already in the launcher.";
    return false;
  }
  items_.push_back(std::move(entry));
  return true;
}

bool AppList::Remove(const std::wstring& id) {
  const auto it = std::find_if(items_.begin(), items_.end(),
                               [&](const AppEntry& e) { return e.id == id; });
  if (it == items_.end()) return false;
  items_.erase(it);
  return true;
}

bool AppList::Rename(const std::wstring& id, const std::wstring& newName) {
  AppEntry* entry = Find(id);
  if (entry == nullptr) return false;
  std::wstring name = TrimCopy(newName);
  if (name.empty()) return false;
  if (name.size() > 120) name.resize(120);
  entry->name = name;
  return true;
}

bool AppList::SetIcon(const std::wstring& id, const std::wstring& iconPath, int iconIndex) {
  AppEntry* entry = Find(id);
  if (entry == nullptr) return false;
  entry->iconPath = iconPath;
  entry->iconIndex = iconIndex < 0 ? 0 : iconIndex;
  return true;
}

int PageAfterMove(int page, int from, int to) {
  if (page == from) return to;
  if (from < to && page > from && page <= to) return page - 1;
  if (from > to && page >= to && page < from) return page + 1;
  return page;
}

bool AppList::MovePage(int from, int to) {
  if (from == to) return false;
  bool changed = false;
  for (AppEntry& entry : items_) {
    const int page = PageAfterMove(entry.page, from, to);
    if (page != entry.page) {
      entry.page = page;
      changed = true;
    }
  }
  return changed;
}

bool AppList::MoveIndex(size_t from, size_t to) {
  if (from >= items_.size() || to >= items_.size() || from == to) return false;
  AppEntry entry = std::move(items_[from]);
  items_.erase(items_.begin() + static_cast<ptrdiff_t>(from));
  items_.insert(items_.begin() + static_cast<ptrdiff_t>(to), std::move(entry));
  return true;
}

bool AppList::MoveBefore(const std::wstring& movingId, const std::wstring& beforeId) {
  const int from = IndexOf(movingId);
  int to = IndexOf(beforeId);
  if (from < 0 || to < 0 || from == to) return false;
  if (from < to) --to;  // account for the element being lifted out
  return MoveIndex(static_cast<size_t>(from), static_cast<size_t>(to));
}

AppEntry* AppList::Find(const std::wstring& id) {
  for (auto& entry : items_) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

const AppEntry* AppList::Find(const std::wstring& id) const {
  for (const auto& entry : items_) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

int AppList::IndexOf(const std::wstring& id) const {
  for (size_t i = 0; i < items_.size(); ++i) {
    if (items_[i].id == id) return static_cast<int>(i);
  }
  return -1;
}

}  // namespace tt
