// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "common/Util.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <cwctype>

namespace tt {
namespace {

std::wstring TrimTrailingShortcutSuffix(std::wstring s) {
  static const wchar_t* kSuffixes[] = {L" - shortcut", L" - Shortcut", L" shortcut"};
  for (const wchar_t* suffix : kSuffixes) {
    const size_t n = std::wcslen(suffix);
    if (s.size() > n && _wcsicmp(s.c_str() + (s.size() - n), suffix) == 0) {
      s.resize(s.size() - n);
      break;
    }
  }
  return s;
}

}  // namespace

std::wstring Widen(std::string_view s) {
  if (s.empty()) return {};
  const int chars = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (chars <= 0) return {};
  std::wstring out(static_cast<size_t>(chars), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), chars);
  return out;
}

std::string Narrow(std::wstring_view s) {
  if (s.empty()) return {};
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0,
                                        nullptr, nullptr);
  if (bytes <= 0) return {};
  std::string out(static_cast<size_t>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), bytes, nullptr,
                      nullptr);
  return out;
}

std::wstring FormatWinError(long code) {
  wchar_t* buffer = nullptr;
  const DWORD len = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, static_cast<DWORD>(code), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);

  std::wstring message;
  if (len > 0 && buffer != nullptr) {
    message.assign(buffer, len);
    LocalFree(buffer);
    while (!message.empty() &&
           (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ' ||
            message.back() == L'.')) {
      message.pop_back();
    }
  }
  wchar_t codeText[32];
  std::swprintf(codeText, 32, L"0x%08lX", static_cast<unsigned long>(code));
  if (message.empty()) return codeText;
  return message + L" (" + codeText + L")";
}

std::wstring LastWinError() { return FormatWinError(GetLastError()); }

std::filesystem::path ExePath() {
  std::wstring buffer(MAX_PATH, L'\0');
  for (;;) {
    const DWORD len = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (len == 0) return {};
    if (len < buffer.size()) {
      buffer.resize(len);
      return std::filesystem::path(buffer);
    }
    buffer.resize(buffer.size() * 2);
    if (buffer.size() > 32768) return {};
  }
}

std::filesystem::path ExeDir() {
  const auto exe = ExePath();
  return exe.empty() ? std::filesystem::path() : exe.parent_path();
}

std::wstring ToLower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
    return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
  });
  return s;
}

bool IEquals(std::wstring_view a, std::wstring_view b) {
  if (a.size() != b.size()) return false;
  return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                              static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

int Scale(int logical, UINT dpi) { return MulDiv(logical, static_cast<int>(dpi), 96); }

UINT DpiForWindowSafe(HWND hwnd) {
  using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
  static auto fn = reinterpret_cast<GetDpiForWindowFn>(
      GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
  if (fn != nullptr && hwnd != nullptr) {
    const UINT dpi = fn(hwnd);
    if (dpi != 0) return dpi;
  }
  HDC dc = GetDC(nullptr);
  const UINT dpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX));
  ReleaseDC(nullptr, dc);
  return dpi == 0 ? 96u : dpi;
}

UINT DpiForMonitorSafe(HMONITOR mon) {
  using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
  static auto fn = reinterpret_cast<GetDpiForMonitorFn>(
      GetProcAddress(GetModuleHandleW(L"shcore.dll"), "GetDpiForMonitor"));
  if (fn != nullptr && mon != nullptr) {
    UINT x = 96, y = 96;
    if (SUCCEEDED(fn(mon, 0 /*MDT_EFFECTIVE_DPI*/, &x, &y)) && x != 0) return x;
  }
  return DpiForWindowSafe(nullptr);
}

std::wstring DisplayNameFromFile(const std::filesystem::path& p) {
  std::error_code ec;
  // A folder is named as a whole: stem() would cut "version 1.2" down to "version 1".
  const bool directory = std::filesystem::is_directory(p, ec);
  std::wstring name = (directory ? p.filename() : p.stem()).wstring();
  if (name.empty()) name = p.filename().wstring();
  name = TrimTrailingShortcutSuffix(name);
  if (name.empty()) name = L"Application";
  return name;
}

std::wstring KindFromPath(const std::filesystem::path& p) {
  std::wstring ext = ToLower(p.extension().wstring());
  if (ext == L".exe") return L"exe";
  if (ext == L".lnk") return L"lnk";
  if (ext == L".url") return L"url";
  // Folders can be launcher entries too (the shutter opens them in Explorer).
  std::error_code ec;
  if (std::filesystem::is_directory(p, ec)) return L"dir";
  return L"";
}

bool IsSupportedPath(const std::filesystem::path& p) { return !KindFromPath(p).empty(); }

std::wstring GuidString() {
  GUID guid{};
  if (FAILED(CoCreateGuid(&guid))) {
    // Extremely unlikely; fall back to a time+thread based identifier.
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%08lx-%08lx-%04x", GetTickCount(), GetCurrentThreadId(),
                  static_cast<unsigned>(GetTickCount64() & 0xFFFF));
    return buf;
  }
  wchar_t text[64]{};
  StringFromGUID2(guid, text, 64);
  std::wstring out(text);
  if (out.size() >= 2 && out.front() == L'{' && out.back() == L'}') {
    out = out.substr(1, out.size() - 2);
  }
  return ToLower(out);
}

std::wstring TimestampForFile() {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  wchar_t buf[32];
  std::swprintf(buf, 32, L"%04u%02u%02u-%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                st.wMinute, st.wSecond);
  return buf;
}

bool PathExists(const std::filesystem::path& p) {
  if (p.empty()) return false;
  const DWORD attrs = GetFileAttributesW(p.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES;
}

std::wstring QuoteForCommandLine(std::wstring_view s) {
  if (s.empty()) return L"\"\"";
  if (s.find_first_of(L" \t\"") == std::wstring_view::npos) return std::wstring(s);
  std::wstring out = L"\"";
  for (wchar_t c : s) {
    if (c == L'"') out.push_back(L'\\');
    out.push_back(c);
  }
  out.push_back(L'"');
  return out;
}

}  // namespace tt
