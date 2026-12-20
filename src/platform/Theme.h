// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// System theme + accent colour resolution (light/dark and Windows accent).
#pragma once

#include "core/Settings.h"

#include <windows.h>

#include <string>

namespace tt {

struct ThemePalette {
  bool dark = true;
  unsigned accent = 0x0078D4;   // 0xRRGGBB
  unsigned surface = 0x202020;  // panel background
  unsigned surfaceAlt = 0x2B2B2B;
  unsigned hover = 0x3A3A3A;
  unsigned border = 0x3C3C3C;
  unsigned text = 0xF5F5F5;
  unsigned textMuted = 0xA8A8A8;
  unsigned danger = 0xFF99A4;
};

// Reads the live Windows accent colour and app theme, then layers the user's
// explicit overrides on top. Re-read on WM_SETTINGCHANGE / WM_THEMECHANGED.
class Theme {
 public:
  static Theme& Instance();

  void ApplySettings(const Settings& settings);
  // Same, but for the parts that do not depend on the system accent (glow, transparency, radius):
  // rebuilding the palette without touching the registry keeps slider drags smooth.
  void ApplyAppearance(const Settings& settings);
  void Refresh();  // re-read system accent + light/dark, keep overrides
  const ThemePalette& Palette() const { return palette_; }
  unsigned Accent() const { return palette_.accent; }
  // Rotate mode: the application ticks a hue and hands the colour in here.
  void SetAccentOverride(unsigned rgb);
  bool Dark() const { return palette_.dark; }

 private:
  Theme();
  enum class AccentMode { Windows, Custom, PerTheme, Rotate };
  AccentMode accentMode_ = AccentMode::Windows;
  unsigned customAccentLight_ = 0xE9EF03;
  unsigned accentOverride_ = 0;   // valid only while Rotate is running
  bool hasAccentOverride_ = false;
  void Rebuild();

  bool forceLight_ = false;
  bool forceDark_ = false;
  bool useCustomAccent_ = false;
  unsigned customAccent_ = 0x0078D4;
  ThemePalette palette_;
};

unsigned ReadSystemAccentColor();
bool ReadSystemUsesDarkMode();

}  // namespace tt
