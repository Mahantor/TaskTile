// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// HKCU Run registration (per-user, no elevation, portable-path aware).
#pragma once

#include <string>

namespace tt {

class StartupRegistrar {
 public:
  static bool Enable(const std::wstring& exePath, std::wstring* error);
  static bool Disable(std::wstring* error);

  // True when a value exists; `registeredPath` receives its contents.
  static bool Query(std::wstring* registeredPath);
  // True when the stored command line points at this exact executable.
  static bool PointsTo(const std::wstring& exePath);
};

}  // namespace tt
