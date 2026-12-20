// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "core/AppEntry.h"

#include "common/Util.h"
#include "core/Settings.h"

#include <nlohmann/json.hpp>

#include <string>

namespace tt {
namespace {

using ojson = nlohmann::ordered_json;

constexpr int kAppsSchemaVersion = 1;

std::wstring Str(const ojson& obj, const char* key) {
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_string()) return {};
  return Widen(it->get<std::string>());
}

}  // namespace

std::string AppListToJson(const AppList& list) {
  ojson root;
  root["schemaVersion"] = kAppsSchemaVersion;

  ojson apps = ojson::array();
  for (const auto& entry : list.Items()) {
    ojson item;
    item["id"] = Narrow(entry.id);
    item["name"] = Narrow(entry.name);
    item["kind"] = Narrow(entry.kind);
    item["target"] = Narrow(entry.target);
    item["arguments"] = Narrow(entry.arguments);
    item["workingDir"] = Narrow(entry.workingDir);
    item["sourcePath"] = Narrow(entry.sourcePath);
    item["iconPath"] = Narrow(entry.iconPath);
    item["iconIndex"] = entry.iconIndex;
    item["page"] = entry.page;
    apps.push_back(std::move(item));
  }
  root["apps"] = std::move(apps);
  return root.dump(2);
}

AppList AppListFromJson(std::string_view text, std::wstring* error,
                        std::vector<std::wstring>* warnings) {
  AppList list;
  ojson root = ojson::parse(text.begin(), text.end(), nullptr, false);
  if (root.is_discarded() || !root.is_object()) {
    if (error) *error = L"apps.json is not valid JSON.";
    return list;
  }

  const auto appsIt = root.find("apps");
  if (appsIt == root.end() || !appsIt->is_array()) {
    if (error) *error = L"apps.json has no \"apps\" array.";
    return list;
  }

  int index = 0;
  for (const auto& item : *appsIt) {
    ++index;
    if (!item.is_object()) {
      if (warnings) warnings->push_back(L"Entry #" + std::to_wstring(index) + L" is not an object.");
      continue;
    }
    AppEntry entry;
    entry.id = Str(item, "id");
    entry.name = Str(item, "name");
    entry.kind = Str(item, "kind");
    entry.target = Str(item, "target");
    entry.arguments = Str(item, "arguments");
    entry.workingDir = Str(item, "workingDir");
    entry.sourcePath = Str(item, "sourcePath");
    entry.iconPath = Str(item, "iconPath");
    const auto iconIndex = item.find("iconIndex");
    if (iconIndex != item.end() && iconIndex->is_number_integer()) {
      entry.iconIndex = iconIndex->get<int>();
    }
    const auto page = item.find("page");
    if (page != item.end() && page->is_number_integer()) {
      entry.page = std::max(0, page->get<int>());   // files written before screens existed have none
    }
    if (entry.target.empty()) {
      if (warnings) {
        warnings->push_back(L"Entry #" + std::to_wstring(index) + L" has no target and was skipped.");
      }
      continue;
    }
    std::wstring addError;
    if (!list.Add(std::move(entry), &addError)) {
      if (warnings) warnings->push_back(addError);
    }
  }
  return list;
}

}  // namespace tt
