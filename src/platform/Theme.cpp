// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "platform/Theme.h"

#include "common/Util.h"

#include <dwmapi.h>

namespace tt {
namespace {

bool ReadRegDword(HKEY root, const wchar_t* subKey, const wchar_t* value, DWORD* out) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(root, subKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
  DWORD type = 0;
  DWORD size = sizeof(DWORD);
  DWORD data = 0;
  const LSTATUS status = RegQueryValueExW(key, value, nullptr, &type,
                                          reinterpret_cast<LPBYTE>(&data), &size);
  RegCloseKey(key);
  if (status != ERROR_SUCCESS || type != REG_DWORD) return false;
  *out = data;
  return true;
}

unsigned MixWithWhite(unsigned rgb, double amount) {
  const unsigned r = (rgb >> 16) & 0xFF;
  const unsigned g = (rgb >> 8) & 0xFF;
  const unsigned b = rgb & 0xFF;
  auto mix = [&](unsigned c) {
    const double v = c + (255.0 - c) * amount;
    return static_cast<unsigned>(v < 0 ? 0 : (v > 255 ? 255 : v));
  };
  return (mix(r) << 16) | (mix(g) << 8) | mix(b);
}

}  // namespace

unsigned ReadSystemAccentColor() {
  // The personalisation accent is stored as 0xAABBGGRR (alpha + BGR).
  DWORD value = 0;
  if (ReadRegDword(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                   L"AccentColorMenu", &value)) {
    const unsigned r = value & 0xFF;
    const unsigned g = (value >> 8) & 0xFF;
    const unsigned b = (value >> 16) & 0xFF;
    if ((r | g | b) != 0) return (r << 16) | (g << 8) | b;
  }
  if (ReadRegDword(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", &value)) {
    const unsigned rgb = value & 0xFFFFFF;
    if (rgb != 0) return rgb;
  }
  DWORD colorization = 0;
  BOOL opaque = FALSE;
  if (SUCCEEDED(DwmGetColorizationColor(&colorization, &opaque))) {
    const unsigned rgb = colorization & 0xFFFFFF;
    if (rgb != 0) return rgb;
  }
  return 0x0078D4;
}

bool ReadSystemUsesDarkMode() {
  DWORD value = 0;
  if (ReadRegDword(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", &value)) {
    return value == 0;
  }
  return true;
}

Theme& Theme::Instance() {
  static Theme instance;
  return instance;
}

Theme::Theme() {
  palette_.accent = ReadSystemAccentColor();
  palette_.dark = ReadSystemUsesDarkMode();
  Rebuild();
}

void Theme::ApplySettings(const Settings& settings) {
  forceLight_ = settings.theme == L"Light";
  forceDark_ = settings.theme == L"Dark";
  if (settings.colorMode == L"Custom") {
    accentMode_ = AccentMode::Custom;
  } else if (settings.colorMode == L"PerTheme") {
    accentMode_ = AccentMode::PerTheme;
  } else if (settings.colorMode == L"Rotate") {
    accentMode_ = AccentMode::Rotate;
  } else {
    accentMode_ = AccentMode::Windows;
  }
  useCustomAccent_ = accentMode_ != AccentMode::Windows;
  customAccent_ = settings.customAccent & 0xFFFFFF;
  customAccentLight_ = settings.customAccentLight & 0xFFFFFF;
  Refresh();
}

void Theme::SetAccentOverride(unsigned rgb) {
  accentOverride_ = rgb & 0xFFFFFF;
  hasAccentOverride_ = true;
  if (accentMode_ != AccentMode::Rotate) return;
  palette_.accent = accentOverride_;
  Rebuild();
}

void Theme::ApplyAppearance(const Settings& settings) {
  forceLight_ = settings.theme == L"Light";
  forceDark_ = settings.theme == L"Dark";
  if (settings.colorMode == L"Custom") {
    accentMode_ = AccentMode::Custom;
  } else if (settings.colorMode == L"PerTheme") {
    accentMode_ = AccentMode::PerTheme;
  } else if (settings.colorMode == L"Rotate") {
    accentMode_ = AccentMode::Rotate;
  } else {
    accentMode_ = AccentMode::Windows;
  }
  useCustomAccent_ = accentMode_ != AccentMode::Windows;
  customAccent_ = settings.customAccent & 0xFFFFFF;
  customAccentLight_ = settings.customAccentLight & 0xFFFFFF;
  Rebuild();
}

void Theme::Refresh() {
  const unsigned systemAccent = ReadSystemAccentColor();
  palette_.dark = forceDark_ ? true : (forceLight_ ? false : ReadSystemUsesDarkMode());
  switch (accentMode_) {
    case AccentMode::Windows:
      palette_.accent = systemAccent;
      break;
    case AccentMode::Custom:
      palette_.accent = customAccent_;
      break;
    case AccentMode::PerTheme:
      // Two colours: the light theme gets its own accent, so switching theme really changes it.
      palette_.accent = palette_.dark ? customAccent_ : customAccentLight_;
      break;
    case AccentMode::Rotate:
      palette_.accent = hasAccentOverride_ ? accentOverride_ : customAccent_;
      break;
  }
  Rebuild();
}

void Theme::Rebuild() {
  if (palette_.dark) {
    palette_.surface = 0x1E1E1E;
    palette_.surfaceAlt = 0x2A2A2A;
    palette_.hover = 0x383838;
    palette_.border = 0x3E3E3E;
    palette_.text = 0xF4F4F5;
    palette_.textMuted = 0x9A9AA0;
    palette_.danger = 0xFF9AA6;
  } else {
    palette_.surface = 0xF7F7F8;
    palette_.surfaceAlt = 0xFFFFFF;
    palette_.hover = 0xE8E8EA;
    palette_.border = 0xD8D8DC;
    palette_.text = 0x17171A;
    palette_.textMuted = 0x5C5C66;
    palette_.danger = 0xC42B1C;
  }
  // Keep the accent readable on both surfaces.
  if (!palette_.dark) {
    const unsigned maxChannel = (palette_.accent >> 16) & 0xFF;
    const unsigned mid = (palette_.accent >> 8) & 0xFF;
    if (maxChannel > 200 && mid > 200) palette_.accent = MixWithWhite(palette_.accent, -0.25);
  }
}

}  // namespace tt
