// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Bounded icon pixel cache. Images are pulled from the shell (IShellItemImageFactory)
// so shortcut and packaged apps render exactly like they do in Explorer.
#pragma once

#include <windows.h>

#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace tt {

struct IconPixels {
  int width = 0;
  int height = 0;
  std::vector<uint32_t> bgra;  // premultiplied BGRA, row-major, top-down
  bool Valid() const { return width > 0 && height > 0 && bgra.size() == static_cast<size_t>(width) * static_cast<size_t>(height); }
};

class IconStore {
 public:
  void Configure(bool enabled, int maxEntries);
  bool Enabled() const { return enabled_; }
  size_t Count() const { return map_.size(); }

  // Returns nullptr when the icon cannot be extracted. Cached by path+index+size.
  const IconPixels* Get(const std::wstring& path, int iconIndex, int sizePx);
  void Clear();
  void Invalidate(const std::wstring& path);

 private:
  struct Item {
    IconPixels pixels;
    std::list<std::string>::iterator order;
  };
  void Trim();

  bool enabled_ = true;
  size_t limit_ = 128;
  std::unordered_map<std::string, Item> map_;
  std::list<std::string> order_;  // front = most recently used
  IconPixels scratch_;            // holds the last uncached extraction (cache switched off)
};

// Exposed for tests/tools.
IconPixels ExtractIconPixels(const std::wstring& path, int iconIndex, int sizePx);

}  // namespace tt
