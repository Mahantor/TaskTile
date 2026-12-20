// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Location of TaskTile's own taskbar button, via UI Automation.
#pragma once

#include <windows.h>

#include <functional>

#include <string>

namespace tt {

// Fills *center with the screen-space centre of the task button that belongs to appUserModelId
// (for example L"TaskTile.Launcher"). Returns false when the shell does not expose the button,
// for example while TaskTile is not running.
bool FindTaskbarButtonCenter(const std::wstring& appUserModelId, POINT* center);

// Same rectangle the hit test uses, in screen coordinates. Used to park the drop catcher exactly
// over the button.
bool FindTaskbarButtonRect(const std::wstring& appUserModelId, RECT* rect);

// The rectangle found last time, without asking the shell again unless it is older than maxAgeMs.
// Used by the overlay's follow timer, which runs often and must stay cheap.
bool GetTaskbarButtonRectCached(RECT* rect, unsigned long long maxAgeMs);
// Asks for a fresh rectangle in the background. Never blocks: UI Automation talks to the shell and
// can take hundreds of milliseconds, which on the UI thread is a frozen window and a busy cursor.
void RequestTaskbarButtonRectRefresh();
void SetTaskbarButtonLogger(std::function<void(const std::wstring&)> logger);

// True when the screen point lies on the taskbar (or its secondary sibling). Cheap: it only walks
// window classes, no UI Automation.
bool IsPointOverTaskbar(POINT point);

// True when the screen point lies on TaskTile's own task button. The click that opens and closes
// the shutter is recognised this way, because the shell does not reliably notify us: it activates
// the window behind the button only when TaskTile is not already in front, and does nothing at all
// while it is.
//
// refreshIfStale = false answers from the cached rectangle only. UI Automation cannot be called
// while the shell is running an OLE drag loop, so a drag in progress must not try to re-read it.
bool IsPointOverOwnTaskbarButton(POINT point, bool refreshIfStale = true);

}  // namespace tt
