// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "TestHarness.h"

#include "core/Settings.h"
#include "storage/JsonApi.h"
#include "ui/Menus.h"

#include <string>

using namespace tt;

namespace {

const char* kFullJson = R"({
  "schemaVersion": 1,
  "general": { "startWithWindows": false, "startMinimized": false, "singleInstance": false },
  "appearance": { "theme": "Dark", "colorMode": "Custom", "hasCustomAccent": true,
                  "customAccent": 1193046, "glowEnabled": false, "glowIntensity": 0.25,
                  "transparency": 0.75, "cornerRadius": 20 },
  "launcher": { "closeAfterLaunch": false, "closeOnOutsideClick": false, "closeOnEscape": false,
                "animationEnabled": false, "animationDuration": 220, "launcherWidth": 320,
                "launcherMaxHeight": 500 },
  "position": { "automaticTaskbarDetection": false, "monitorMode": "Primary", "offsetX": 12,
                "offsetY": -8, "tileWidth": 64, "tileHeight": 40 },
  "performance": { "iconCacheEnabled": false, "maxIconCacheSize": 64, "lazyIconLoading": false }
})";

TEST(PickerColourRoundTrip) {
  // 219, 235, 6 (yellow-green) stored as 0xRRGGBB must survive a trip through COLORREF (0xBBGGRR).
  const unsigned rgb = 0x00DBEB06u;
  const COLORREF cref = tt::dialogs::ColorRefFromRgb(rgb);
  CHECK_EQ(static_cast<unsigned>(cref), 0x0006EBDBu);  // BGR layout of the same colour
  CHECK_EQ(tt::dialogs::RgbFromColorRef(cref), rgb);
  // And the other way round, so a swapped red/blue can never slip through unnoticed:
  // RGB(6, 235, 219) is the colour 0x0006EBDB.
  CHECK_EQ(tt::dialogs::RgbFromColorRef(RGB(6, 235, 219)), 0x0006EBDBu);
}

}  // namespace

TEST(SettingsDefaultsMatchSpecification) {
  const Settings s = SettingsDefaults();
  CHECK(s.startWithWindows);
  CHECK(s.startMinimized);
  CHECK(s.singleInstance);
  // The defaults are the tuned setup the application ships with: dark, warm brown accent at
  // 92.8% opacity with 23px corners, AradVF type at weight 600, Glide at 190ms with three
  // screens and the "A" bead row under the command buttons.
  CHECK_EQ(s.theme, std::wstring(L"Dark"));
  CHECK_EQ(s.colorMode, std::wstring(L"Adaptive"));
  CHECK(s.hasCustomAccent);
  CHECK_EQ(s.customAccent, 0x0060502Bu);
  CHECK_EQ(s.scrollbarColorMode, std::wstring(L"Custom"));
  CHECK_EQ(s.scrollbarColor, 0x00FFEC00u);
  CHECK(!s.scrollbarFollowAccent);
  CHECK_EQ(s.scrollbarOpacity, 100);
  CHECK(!s.glowEnabled);
  CHECK_NEAR(s.glowIntensity, 0.5604, 0.001);
  CHECK_NEAR(s.transparency, 0.9285, 0.001);
  CHECK_EQ(s.cornerRadius, 23);
  CHECK_EQ(s.appFontFamily, std::wstring(L"AradVF"));
  CHECK_NEAR(s.uiTextScale, 1.25, 1e-9);
  CHECK_EQ(s.uiTextWeight, 600);
  CHECK_EQ(s.launcherItemFontFamily, std::wstring(L"AradVF"));
  CHECK_EQ(s.animationDuration, 190);
  CHECK_EQ(s.launcherAnimation, std::wstring(L"Glide"));
  CHECK_EQ(s.launcherWidth, 240);
  CHECK_EQ(s.launcherMaxHeight, 480);
  CHECK_EQ(s.launcherItemFontSize, 17);
  CHECK_EQ(s.launcherItemIconSize, 46);
  CHECK_EQ(s.launcherActionsOrder, std::wstring(L"Exit,Add,Refresh,Settings"));
  CHECK_EQ(s.pagerStyle, std::wstring(L"A"));
  CHECK_EQ(s.launcherPageCount, 3);
  CHECK(s.keepLastPage);
  CHECK(s.pagerAtBottom);
  CHECK_EQ(s.pagerColour, 0x00F5FF69u);
  CHECK_EQ(s.tileWidth, 50);
  CHECK_EQ(s.tileHeight, 34);
  CHECK_EQ(s.maxIconCacheSize, 128);
  CHECK(s.iconCacheEnabled);
  CHECK(!s.backgroundPolling);
}

TEST(SettingsRoundTripPreservesEveryField) {
  std::wstring error;
  const Settings loaded = SettingsFromJson(kFullJson, &error);
  CHECK(error.empty());

  const std::string saved = SettingsToJson(loaded);
  std::wstring secondError;
  const Settings reloaded = SettingsFromJson(saved, &secondError);
  CHECK(secondError.empty());
  CHECK(SettingsEquals(loaded, reloaded));

  // Explicit literal checks so the round-trip cannot pass on a shared bug.
  CHECK(!reloaded.startWithWindows);
  CHECK_EQ(reloaded.theme, std::wstring(L"Dark"));
  CHECK(reloaded.hasCustomAccent);
  CHECK_EQ(reloaded.customAccent, 0x123456u);
  CHECK_NEAR(reloaded.transparency, 0.75, 1e-9);
  CHECK_EQ(reloaded.cornerRadius, 20);
  CHECK_EQ(reloaded.animationDuration, 220);
  CHECK_EQ(reloaded.launcherWidth, 320);
  CHECK_EQ(reloaded.offsetY, -8);
  CHECK_EQ(reloaded.tileWidth, 64);
  CHECK_EQ(reloaded.maxIconCacheSize, 64);
}

TEST(SettingsSanitizeClampsOutOfRangeValues) {
  const char* raw = R"({
    "appearance": { "theme": "Neon", "glowIntensity": 5.0, "transparency": 12.0,
                    "cornerRadius": 400 },
    "launcher": { "animationDuration": 100000, "launcherWidth": 20, "launcherMaxHeight": 99999 },
    "position": { "tileWidth": 1, "tileHeight": 4000, "offsetX": -999999 },
    "performance": { "maxIconCacheSize": 3, "backgroundPolling": true }
  })";
  std::wstring error;
  Settings s = SettingsFromJson(raw, &error);
  CHECK(error.empty());
  CHECK_EQ(s.theme, std::wstring(L"System"));  // unknown enum falls back
  CHECK_EQ(s.glowIntensity, 1.0);
  CHECK_EQ(s.transparency, 1.0);
  CHECK_EQ(s.cornerRadius, 28);
  CHECK_EQ(s.animationDuration, 400);
  CHECK_EQ(s.launcherWidth, 160);
  CHECK_EQ(s.launcherMaxHeight, 1200);
  CHECK_EQ(s.tileWidth, 32);
  CHECK_EQ(s.tileHeight, 96);
  CHECK_EQ(s.offsetX, -4000);
  CHECK_EQ(s.maxIconCacheSize, 8);
  CHECK(!s.backgroundPolling);  // polling is not a supported mode
}

TEST(SettingsMissingKeysUseDefaults) {
  std::wstring error;
  const Settings s = SettingsFromJson(R"({ "general": { "startWithWindows": false } })", &error);
  CHECK(error.empty());
  CHECK(!s.startWithWindows);
  CHECK(s.startMinimized);
  CHECK_EQ(s.launcherWidth, 240);
}

TEST(SettingsCorruptJsonReportsErrorAndFallsBack) {
  std::wstring error;
  const Settings s = SettingsFromJson("{ this is not json", &error);
  CHECK(!error.empty());
  CHECK(SettingsEquals(s, SettingsDefaults()));
}

TEST(SettingsWrongTypesAreIgnoredNotFatal) {
  std::wstring error;
  const Settings s = SettingsFromJson(
      R"({ "appearance": { "glowIntensity": "high", "theme": 42 },
           "launcher": { "animationDuration": null } })",
      &error);
  CHECK(error.empty());
  CHECK_NEAR(s.glowIntensity, 0.5604, 0.001);
  CHECK_EQ(s.theme, std::wstring(L"Dark"));
  CHECK_EQ(s.animationDuration, 190);
}

TEST(SettingsAnimationZeroDisabledDrawsNoFrames) {
  Settings s = SettingsDefaults();
  s.animationDuration = 0;
  SettingsSanitize(s);
  CHECK(!s.animationEnabled);
}
