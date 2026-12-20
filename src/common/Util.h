// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Common helpers shared by the core library and the UI layer.
#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace tt {

std::wstring Widen(std::string_view s);
std::string Narrow(std::wstring_view s);

// "Access is denied. (0x00000005)" style, for user-facing messages and logs.
std::wstring FormatWinError(long code);
std::wstring LastWinError();

std::filesystem::path ExePath();
std::filesystem::path ExeDir();

std::wstring ToLower(std::wstring s);
bool IEquals(std::wstring_view a, std::wstring_view b);

int Scale(int logical, UINT dpi);
UINT DpiForWindowSafe(HWND hwnd);
UINT DpiForMonitorSafe(HMONITOR mon);

std::wstring DisplayNameFromFile(const std::filesystem::path& p);
std::wstring KindFromPath(const std::filesystem::path& p);
bool IsSupportedPath(const std::filesystem::path& p);

std::wstring GuidString();
std::wstring TimestampForFile();

// True when `path` exists on disk (does not follow .lnk shortcuts).
bool PathExists(const std::filesystem::path& p);

std::wstring QuoteForCommandLine(std::wstring_view s);

}  // namespace tt
