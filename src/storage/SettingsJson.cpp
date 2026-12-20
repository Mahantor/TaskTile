// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "core/Settings.h"

#include "common/Util.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <string>

namespace tt {
namespace {

using ojson = nlohmann::ordered_json;

int ClampInt(int value, int lo, int hi) { return value < lo ? lo : (value > hi ? hi : value); }
double ClampDouble(double value, double lo, double hi) {
  if (!std::isfinite(value)) return lo;
  return value < lo ? lo : (value > hi ? hi : value);
}

const ojson* Child(const ojson& root, const char* key) {
  const auto it = root.find(key);
  if (it == root.end() || !it->is_object()) return nullptr;
  return &(*it);
}

bool ReadBool(const ojson* obj, const char* key, bool fallback) {
  if (obj == nullptr) return fallback;
  const auto it = obj->find(key);
  if (it == obj->end() || !it->is_boolean()) return fallback;
  return it->get<bool>();
}

int ReadInt(const ojson* obj, const char* key, int fallback) {
  if (obj == nullptr) return fallback;
  const auto it = obj->find(key);
  if (it == obj->end()) return fallback;
  if (it->is_number_integer()) return it->get<int>();
  if (it->is_number_float()) return static_cast<int>(std::lround(it->get<double>()));
  return fallback;
}

double ReadDouble(const ojson* obj, const char* key, double fallback) {
  if (obj == nullptr) return fallback;
  const auto it = obj->find(key);
  if (it == obj->end() || !it->is_number()) return fallback;
  return it->get<double>();
}

std::wstring ReadString(const ojson* obj, const char* key, const std::wstring& fallback) {
  if (obj == nullptr) return fallback;
  const auto it = obj->find(key);
  if (it == obj->end()) return fallback;
  if (it->is_string()) return Widen(it->get<std::string>());
  // Older files stored wide strings as arrays of code points (that is what assigning a std::wstring
  // to the json value used to do). Read them back instead of silently dropping the setting.
  if (it->is_array()) {
    std::wstring value;
    for (const auto& item : *it) {
      if (!item.is_number_integer()) return fallback;
      value.push_back(static_cast<wchar_t>(item.get<long long>()));
    }
    return value;
  }
  return fallback;
}

}  // namespace

Settings SettingsDefaults() { return Settings{}; }

void SettingsSanitize(Settings& s) {
  s.schemaVersion = kSettingsSchemaVersion;

  if (s.theme != L"System" && s.theme != L"Light" && s.theme != L"Dark") s.theme = L"System";
  // (the colour mode is validated further down, once every mode this build knows is listed)
  if (s.monitorMode != L"Primary") s.monitorMode = L"Primary";

  if (s.hasCustomAccent) {
    s.customAccent &= 0x00FFFFFFu;
  } else {
    s.customAccent = 0x0078D4u;
  }

  s.glowIntensity = ClampDouble(s.glowIntensity, 0.0, 1.0);
  s.transparency = ClampDouble(s.transparency, 0.3, 1.0);
  s.cornerRadius = ClampInt(s.cornerRadius, 0, 28);
  if (s.appFontFamily.size() > 128) s.appFontFamily.resize(128);
  if (!(s.uiTextScale >= 0.85 && s.uiTextScale <= 1.45)) s.uiTextScale = 1.25;
  if (s.uiTextWeight < 300 || s.uiTextWeight > 700) s.uiTextWeight = 600;
  s.uiTextWeight -= s.uiTextWeight % 50;   // snap to a weight the type scale really has
  s.customAccentLight &= 0xFFFFFF;
  if (!(s.accentRotateSpeed >= 0.05 && s.accentRotateSpeed <= 1.5)) s.accentRotateSpeed = 0.35;
  // Only the four modes this build knows: an unknown value falls back to the Windows accent.
  if (s.colorMode != L"Custom" && s.colorMode != L"PerTheme" && s.colorMode != L"Rotate") {
    s.colorMode = L"Adaptive";
  }
  if (s.launcherItemFontFamily.size() > 128) s.launcherItemFontFamily.resize(128);

  s.animationDuration = ClampInt(s.animationDuration, 0, 400);
  // Every style the picker offers must survive the sanitiser, or choosing it silently falls back.
  const wchar_t* const kStyles[] = {L"Curtain", L"Slide", L"Pop", L"Spring",
                                    L"Bloom",   L"Glide", L"Fade"};
  bool styleKnown = false;
  for (const wchar_t* style : kStyles) {
    if (s.launcherAnimation == style) styleKnown = true;
  }
  if (!styleKnown) s.launcherAnimation = L"Glide";
  // Style tokens are shared with the pager picker, so only those ids survive. "A" (the bar that
  // slides along the bead row) is the style that ships with the screens.
  const wchar_t* const kPagerStyles[] = {L"A", L"B", L"C", L"D", L"E", L"F", L"G", L"I",
                                         L"J", L"K", L"L", L"2", L"3", L"5", L"7", L"O"};
  bool pagerKnown = false;
  for (const wchar_t* id : kPagerStyles) {
    if (s.pagerStyle == id) pagerKnown = true;
  }
  if (!pagerKnown) s.pagerStyle = L"A";
  s.launcherPageCount = ClampInt(s.launcherPageCount, 1, 9);
  s.launcherPage = ClampInt(s.launcherPage, 0, s.launcherPageCount - 1);
  s.launcherWidth = ClampInt(s.launcherWidth, 160, 600);
  s.launcherItemFontSize = ClampInt(s.launcherItemFontSize, 11, 26);
  s.launcherItemIconSize = ClampInt(s.launcherItemIconSize, 16, 96);
  s.launcherMaxHeight = ClampInt(s.launcherMaxHeight, 160, 1200);

  s.offsetX = ClampInt(s.offsetX, -4000, 4000);
  s.offsetY = ClampInt(s.offsetY, -4000, 4000);
  s.tileWidth = ClampInt(s.tileWidth, 32, 160);
  s.tileHeight = ClampInt(s.tileHeight, 24, 96);

  s.maxIconCacheSize = ClampInt(s.maxIconCacheSize, 8, 1024);
  s.backgroundPolling = false;  // not supported by design; no polling exists

  if (s.animationDuration == 0) s.animationEnabled = false;
}

bool SettingsEquals(const Settings& a, const Settings& b) {
  return a.startWithWindows == b.startWithWindows && a.startMinimized == b.startMinimized &&
         a.singleInstance == b.singleInstance && a.hotkeyEnabled == b.hotkeyEnabled && a.theme == b.theme &&
         a.colorMode == b.colorMode && a.hasCustomAccent == b.hasCustomAccent &&
         a.customAccent == b.customAccent && a.glowEnabled == b.glowEnabled &&
         a.scrollbarColorMode == b.scrollbarColorMode && a.scrollbarColor == b.scrollbarColor && a.scrollbarFollowAccent == b.scrollbarFollowAccent &&
         a.scrollbarOpacity == b.scrollbarOpacity && a.scrollbarGlow == b.scrollbarGlow &&
         a.scrollbarWidth == b.scrollbarWidth &&
         a.glowIntensity == b.glowIntensity && a.transparency == b.transparency &&
         a.cornerRadius == b.cornerRadius && a.appFontFamily == b.appFontFamily &&
         a.uiTextScale == b.uiTextScale && a.uiTextWeight == b.uiTextWeight &&
         a.customAccentLight == b.customAccentLight &&
         a.accentRotateSpeed == b.accentRotateSpeed &&
         a.launcherItemFontFamily == b.launcherItemFontFamily && a.closeAfterLaunch == b.closeAfterLaunch &&
         a.closeOnOutsideClick == b.closeOnOutsideClick && a.closeOnEscape == b.closeOnEscape &&
         a.animationEnabled == b.animationEnabled && a.animationDuration == b.animationDuration &&
         a.launcherAnimation == b.launcherAnimation &&
         a.launcherWidth == b.launcherWidth && a.launcherMaxHeight == b.launcherMaxHeight &&
         a.launcherItemFontSize == b.launcherItemFontSize &&
         a.launcherItemIconSize == b.launcherItemIconSize &&
         a.launcherActionsPlacement == b.launcherActionsPlacement &&
         a.launcherActionsRowsSwapped == b.launcherActionsRowsSwapped &&
         a.launcherActionsOrder == b.launcherActionsOrder && a.pagerStyle == b.pagerStyle &&
         a.launcherPageCount == b.launcherPageCount && a.launcherPage == b.launcherPage &&
         a.keepLastPage == b.keepLastPage && a.pagerAtBottom == b.pagerAtBottom &&
         a.pagerColour == b.pagerColour &&
         a.automaticTaskbarDetection == b.automaticTaskbarDetection &&
         a.monitorMode == b.monitorMode && a.offsetX == b.offsetX && a.offsetY == b.offsetY &&
         a.tileWidth == b.tileWidth && a.tileHeight == b.tileHeight &&
         a.showFloatingTile == b.showFloatingTile && a.showTaskbarButton == b.showTaskbarButton &&
         a.iconCacheEnabled == b.iconCacheEnabled &&
         a.maxIconCacheSize == b.maxIconCacheSize && a.lazyIconLoading == b.lazyIconLoading;
}

std::string SettingsToJson(const Settings& in) {
  Settings s = in;
  SettingsSanitize(s);

  ojson root;
  root["schemaVersion"] = kSettingsSchemaVersion;

  ojson general;
  general["startWithWindows"] = s.startWithWindows;
  general["startMinimized"] = s.startMinimized;
  general["singleInstance"] = s.singleInstance;
  general["hotkeyEnabled"] = s.hotkeyEnabled;
  root["general"] = general;

  ojson appearance;
  appearance["theme"] = Narrow(s.theme);
  appearance["colorMode"] = Narrow(s.colorMode);
  appearance["hasCustomAccent"] = s.hasCustomAccent;
  appearance["customAccent"] = s.customAccent;
  appearance["scrollbarColorMode"] = Narrow(s.scrollbarColorMode);
  appearance["scrollbarColor"] = s.scrollbarColor;
  appearance["scrollbarFollowAccent"] = s.scrollbarFollowAccent;
  appearance["scrollbarOpacity"] = s.scrollbarOpacity;
  appearance["scrollbarGlow"] = s.scrollbarGlow;
  appearance["scrollbarWidth"] = s.scrollbarWidth;
  appearance["glowEnabled"] = s.glowEnabled;
  appearance["glowIntensity"] = s.glowIntensity;
  appearance["transparency"] = s.transparency;
  appearance["cornerRadius"] = s.cornerRadius;
  appearance["appFont"] = Narrow(s.appFontFamily);
  appearance["uiTextScale"] = s.uiTextScale;
  appearance["uiTextWeight"] = s.uiTextWeight;
  appearance["customAccentLight"] = static_cast<int>(s.customAccentLight);
  appearance["accentRotateSpeed"] = s.accentRotateSpeed;
  appearance["itemFont"] = Narrow(s.launcherItemFontFamily);
  root["appearance"] = appearance;

  ojson launcher;
  launcher["closeAfterLaunch"] = s.closeAfterLaunch;
  launcher["closeOnOutsideClick"] = s.closeOnOutsideClick;
  launcher["closeOnEscape"] = s.closeOnEscape;
  launcher["animationEnabled"] = s.animationEnabled;
  launcher["animationDuration"] = s.animationDuration;
  launcher["animationStyle"] = Narrow(s.launcherAnimation);
  launcher["launcherWidth"] = s.launcherWidth;
  launcher["itemFontSize"] = s.launcherItemFontSize;
  launcher["itemIconSize"] = s.launcherItemIconSize;
  launcher["launcherMaxHeight"] = s.launcherMaxHeight;
  launcher["actionsPlacement"] = Narrow(s.launcherActionsPlacement);
  launcher["actionsRowsSwapped"] = s.launcherActionsRowsSwapped;
  launcher["actionsOrder"] = Narrow(s.launcherActionsOrder);
  launcher["pagerStyle"] = Narrow(s.pagerStyle);
  launcher["pageCount"] = s.launcherPageCount;
  launcher["page"] = s.launcherPage;
  launcher["keepLastPage"] = s.keepLastPage;
  launcher["pagerAtBottom"] = s.pagerAtBottom;
  launcher["pagerColour"] = static_cast<int>(s.pagerColour);
  root["launcher"] = launcher;

  ojson position;
  position["automaticTaskbarDetection"] = s.automaticTaskbarDetection;
  position["monitorMode"] = Narrow(s.monitorMode);
  position["offsetX"] = s.offsetX;
  position["offsetY"] = s.offsetY;
  position["tileWidth"] = s.tileWidth;
  position["tileHeight"] = s.tileHeight;
  position["showFloatingTile"] = s.showFloatingTile;
  position["showTaskbarButton"] = s.showTaskbarButton;
  position["pinHintShown"] = s.pinHintShown;
  root["position"] = position;

  ojson performance;
  performance["iconCacheEnabled"] = s.iconCacheEnabled;
  performance["maxIconCacheSize"] = s.maxIconCacheSize;
  performance["lazyIconLoading"] = s.lazyIconLoading;
  performance["backgroundPolling"] = false;
  root["performance"] = performance;

  return root.dump(2);
}

Settings SettingsFromJson(std::string_view text, std::wstring* error) {
  Settings s = SettingsDefaults();
  ojson root = ojson::parse(text.begin(), text.end(), nullptr, false);
  if (root.is_discarded() || !root.is_object()) {
    if (error) *error = L"settings.json is not valid JSON; defaults were applied.";
    return s;
  }

  s.schemaVersion = ReadInt(&root, "schemaVersion", kSettingsSchemaVersion);

  const ojson* general = Child(root, "general");
  s.startWithWindows = ReadBool(general, "startWithWindows", s.startWithWindows);
  s.startMinimized = ReadBool(general, "startMinimized", s.startMinimized);
  s.singleInstance = ReadBool(general, "singleInstance", s.singleInstance);
  s.hotkeyEnabled = ReadBool(general, "hotkeyEnabled", s.hotkeyEnabled);

  const ojson* appearance = Child(root, "appearance");
  s.theme = ReadString(appearance, "theme", s.theme);
  s.colorMode = ReadString(appearance, "colorMode", s.colorMode);
  s.hasCustomAccent = ReadBool(appearance, "hasCustomAccent", s.hasCustomAccent);
  s.customAccent = static_cast<unsigned int>(
      ReadInt(appearance, "customAccent", static_cast<int>(s.customAccent)));
  s.scrollbarColorMode = ReadString(appearance, "scrollbarColorMode", s.scrollbarColorMode);
  s.scrollbarColor = static_cast<unsigned int>(
      ReadInt(appearance, "scrollbarColor", static_cast<int>(s.scrollbarColor))) & 0xFFFFFFu;
  s.scrollbarOpacity = ReadInt(appearance, "scrollbarOpacity", s.scrollbarOpacity);
  s.scrollbarGlow = ReadInt(appearance, "scrollbarGlow", s.scrollbarGlow);
  s.scrollbarWidth = ReadInt(appearance, "scrollbarWidth", s.scrollbarWidth);
  s.scrollbarFollowAccent = ReadBool(appearance, "scrollbarFollowAccent", s.scrollbarFollowAccent);
  s.glowEnabled = ReadBool(appearance, "glowEnabled", s.glowEnabled);
  s.glowIntensity = ReadDouble(appearance, "glowIntensity", s.glowIntensity);
  s.transparency = ReadDouble(appearance, "transparency", s.transparency);
  s.cornerRadius = ReadInt(appearance, "cornerRadius", s.cornerRadius);
  s.appFontFamily = ReadString(appearance, "appFont", s.appFontFamily);
  s.uiTextScale = ReadDouble(appearance, "uiTextScale", s.uiTextScale);
  s.uiTextWeight = ReadInt(appearance, "uiTextWeight", s.uiTextWeight);
  s.customAccentLight = static_cast<unsigned>(
      ReadInt(appearance, "customAccentLight", static_cast<int>(s.customAccentLight))) & 0xFFFFFFu;
  s.accentRotateSpeed = ReadDouble(appearance, "accentRotateSpeed", s.accentRotateSpeed);
  s.launcherItemFontFamily = ReadString(appearance, "itemFont", s.launcherItemFontFamily);

  const ojson* launcher = Child(root, "launcher");
  s.closeAfterLaunch = ReadBool(launcher, "closeAfterLaunch", s.closeAfterLaunch);
  s.closeOnOutsideClick = ReadBool(launcher, "closeOnOutsideClick", s.closeOnOutsideClick);
  s.closeOnEscape = ReadBool(launcher, "closeOnEscape", s.closeOnEscape);
  s.animationEnabled = ReadBool(launcher, "animationEnabled", s.animationEnabled);
  s.animationDuration = ReadInt(launcher, "animationDuration", s.animationDuration);
  s.launcherAnimation = ReadString(launcher, "animationStyle", s.launcherAnimation);
  s.launcherWidth = ReadInt(launcher, "launcherWidth", s.launcherWidth);
  s.launcherItemFontSize = ReadInt(launcher, "itemFontSize", s.launcherItemFontSize);
  s.launcherItemIconSize = ReadInt(launcher, "itemIconSize", s.launcherItemIconSize);
  s.launcherMaxHeight = ReadInt(launcher, "launcherMaxHeight", s.launcherMaxHeight);
  s.launcherActionsPlacement = ReadString(launcher, "actionsPlacement", s.launcherActionsPlacement);
  s.launcherActionsRowsSwapped =
      ReadBool(launcher, "actionsRowsSwapped", s.launcherActionsRowsSwapped);
  s.launcherActionsOrder = ReadString(launcher, "actionsOrder", s.launcherActionsOrder);
  s.pagerStyle = ReadString(launcher, "pagerStyle", s.pagerStyle);
  s.launcherPageCount = ReadInt(launcher, "pageCount", s.launcherPageCount);
  s.launcherPage = ReadInt(launcher, "page", s.launcherPage);
  s.keepLastPage = ReadBool(launcher, "keepLastPage", s.keepLastPage);
  s.pagerAtBottom = ReadBool(launcher, "pagerAtBottom", s.pagerAtBottom);
  s.pagerColour = static_cast<unsigned>(ReadInt(launcher, "pagerColour",
                                                static_cast<int>(s.pagerColour))) &
                  0xFFFFFFu;

  const ojson* position = Child(root, "position");
  s.automaticTaskbarDetection =
      ReadBool(position, "automaticTaskbarDetection", s.automaticTaskbarDetection);
  s.monitorMode = ReadString(position, "monitorMode", s.monitorMode);
  s.offsetX = ReadInt(position, "offsetX", s.offsetX);
  s.offsetY = ReadInt(position, "offsetY", s.offsetY);
  s.tileWidth = ReadInt(position, "tileWidth", s.tileWidth);
  s.tileHeight = ReadInt(position, "tileHeight", s.tileHeight);
  s.showFloatingTile = false;   // the floating tile was removed; never turn it back on
  (void)position;
  s.showTaskbarButton = ReadBool(position, "showTaskbarButton", s.showTaskbarButton);
  s.pinHintShown = ReadBool(position, "pinHintShown", s.pinHintShown);

  const ojson* performance = Child(root, "performance");
  s.iconCacheEnabled = ReadBool(performance, "iconCacheEnabled", s.iconCacheEnabled);
  s.maxIconCacheSize = ReadInt(performance, "maxIconCacheSize", s.maxIconCacheSize);
  s.lazyIconLoading = ReadBool(performance, "lazyIconLoading", s.lazyIconLoading);

  SettingsSanitize(s);
  return s;
}

}  // namespace tt
