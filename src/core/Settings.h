// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Persisted configuration model. Values are always funnelled through
// SettingsSanitize() before being used, so a hand-edited file cannot put the
// application into an invalid state.
#pragma once

#include <string>

namespace tt {

constexpr int kSettingsSchemaVersion = 1;

struct Settings {
  int schemaVersion = kSettingsSchemaVersion;

  // General
  bool startWithWindows = true;
  bool startMinimized = true;
  bool singleInstance = true;
  // Ctrl+Alt+Space toggles the shutter; the only entry point that needs no taskbar pin.
  bool hotkeyEnabled = true;

  // Appearance
  std::wstring theme = L"Dark";        // System | Light | Dark
  std::wstring colorMode = L"Adaptive";  // Adaptive | Custom
  bool hasCustomAccent = true;
  unsigned int customAccent = 0x0060502B;  // 0xRRGGBB, the tuned warm brown
  // Scroll bar: colour, opacity, glow and width are all user settings.
  std::wstring scrollbarColorMode = L"Custom";  // Auto | Accent | Custom
  unsigned int scrollbarColor = 0x00FFEC00;     // 0xRRGGBB, used when the mode is Custom
  // True while the bar colour is still tied to the accent (the default). Picking a colour in the
  // "Bar colour" row clears it so the bar can differ from the accent without touching the accent.
  bool scrollbarFollowAccent = false;
  int scrollbarOpacity = 100;                   // percent
  int scrollbarGlow = 0;                        // percent: soft halo around the bar
  int scrollbarWidth = 3;                       // logical px
  bool glowEnabled = false;
  double glowIntensity = 0.5603715170278638;   // 0..1
  double transparency = 0.9284829721362229;  // 0.3..1
  int cornerRadius = 23;        // logical px
  // Font families by name; empty means the bundled MiSans faces.
  std::wstring appFontFamily = L"AradVF";
  // The settings window's own type: a size multiplier and a weight offset over the design scale.
  // Accent modes: Adaptive (Windows), Custom, PerTheme (a colour per theme) and Rotate (hue drift).
  unsigned customAccentLight = 0xE9EF03;   // used by PerTheme when the light theme is active
  double accentRotateSpeed = 0.35;         // hue turns per second in Rotate mode
  double uiTextScale = 1.25;   // 0.85 .. 1.45; 1.25 is the tuned default
  int uiTextWeight = 600;     // 300 .. 700, the weight every label is built from
  std::wstring launcherItemFontFamily = L"AradVF";  // empty = follow the interface font

  // Launcher
  bool closeAfterLaunch = true;
  bool closeOnOutsideClick = true;
  bool closeOnEscape = true;
  bool animationEnabled = true;
  int animationDuration = 190;  // ms; a quick but readable glide
  // How the shutter appears: Curtain (unrolls from the taskbar), Slide (rises), Pop (springs) or
  // Fade (fades in place).
  std::wstring launcherAnimation = L"Glide";
  // The narrowest the shutter may be; it still grows past this when a name needs the room.
  int launcherWidth = 240;      // logical px
  int launcherMaxHeight = 480;  // logical px
  // Row typography. The row height follows the larger of the two, so both can be grown without the
  // list spilling out of its own rows.
  int launcherItemFontSize = 17;  // logical px
  int launcherItemIconSize = 46;  // logical px
  // Where the four command buttons sit in the shutter: "Bottom" (default) or "Top". The card can be
  // dragged to the other end, and the choice is kept here.
  std::wstring launcherActionsPlacement = L"Bottom";
  // The two rows of the command block: false = {Add, Refresh} above {Exit, Settings}.
  bool launcherActionsRowsSwapped = false;
  // Bar order of the four commands, left to right.
  std::wstring launcherActionsOrder = L"Exit,Add,Refresh,Settings";
  // The page indicator above the shutter: one of A, B, C, D, E, F, G, I, J, K, L, 2, 3, 5, 7, O.
  std::wstring pagerStyle = L"A";
  // Screens: each one is its own shutter with its own items, and the pager above the shutter moves
  // between them. `launcherPage` is the screen last on show; `keepLastPage` decides whether opening
  // the shutter returns there or always starts on the first screen.
  int launcherPageCount = 3;   // 1..9
  int launcherPage = 0;        // 0-based index of the screen last shown
  bool keepLastPage = true;
  // Where the page beads sit: above the shutter or under the four command buttons (default).
  bool pagerAtBottom = true;
  // Colour of the active bead, 0xRRGGBB. 0 keeps the beads on the accent colour.
  unsigned pagerColour = 0x00F5FF69;

  // Position
  bool automaticTaskbarDetection = true;
  std::wstring monitorMode = L"Primary";  // Primary
  int offsetX = -280;
  int offsetY = 0;
  int tileWidth = 50;
  int tileHeight = 34;
  // The floating tile is optional: the default surface is the taskbar + shutter.
  bool showFloatingTile = false;
  // Keep a real TaskTile button on the taskbar while the process runs (Windows never lets an
  // application pin itself, so this is what makes the launcher reachable without a manual pin).
  bool showTaskbarButton = true;
  bool pinHintShown = true;

  // Performance
  bool iconCacheEnabled = true;
  int maxIconCacheSize = 128;
  bool lazyIconLoading = true;
  bool backgroundPolling = false;  // deliberately fixed off

  bool IsDarkTheme() const { return theme == L"Dark"; }
};

Settings SettingsDefaults();
// Clamps every numeric value and validates every enumerated string.
void SettingsSanitize(Settings& s);
bool SettingsEquals(const Settings& a, const Settings& b);

}  // namespace tt
