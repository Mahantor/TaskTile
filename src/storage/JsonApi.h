// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Thin wrapper so only a couple of translation units see nlohmann/json.
#pragma once

#include "core/AppEntry.h"
#include "core/Settings.h"

#include <string>
#include <string_view>
#include <vector>

namespace tt {

std::string SettingsToJson(const Settings& settings);
Settings SettingsFromJson(std::string_view text, std::wstring* error);
std::string AppListToJson(const AppList& list);
AppList AppListFromJson(std::string_view text, std::wstring* error,
                        std::vector<std::wstring>* warnings);

}  // namespace tt
