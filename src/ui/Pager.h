// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// The page indicator that floats above the shutter: fifteen hand-drawn designs, one per settings
// card. Everything is laid out in logical units and multiplied by the monitor scale, so the same
// geometry serves the live shutter and the small previews inside the settings window.
#pragma once

#include <windows.h>

#include <d2d1.h>

#include <string>
#include <vector>

namespace tt {

struct PagerStyleInfo {
  const wchar_t* id;
  const wchar_t* name;
  const wchar_t* hint;
};

int PagerStyleCount();
const PagerStyleInfo& PagerStyleAt(int index);
int PagerStyleIndex(const std::wstring& id);   // -1 when the id is unknown
std::wstring PagerStyleLabel(const std::wstring& id);   // "J · Beads on a thread"

// Page slots in `area`, left to right. Exposed so the shutter can hit-test exactly what it drew.
std::vector<RECT> PagerSlots(const RECT& area, int count, const std::wstring& style, int active,
                             float scale, bool hovered);

// A bead handing over to another: DrawPager draws the lit mark on its way from slot `from` to the
// active slot, `t` being the 0..1 progress along the strip and `arc` a 0..1..0 mid-travel bulge.
// Only the mark travels; the slots stay where they are. The thumbnail previews pass none.
struct PagerMotion {
  int from = 0;
  int to = 0;
  float t = 1.0f;
  float arc = 0.0f;
};

// `beadRgb` (0xRRGGBB, 0 = follow the accent) recolours everything the accent paints in the strip.
void DrawPager(ID2D1RenderTarget* rt, const RECT& area, int count, int active,
               const std::wstring& style, float scale, bool dark, bool hovered, int hoverIndex,
               unsigned beadRgb = 0, const PagerMotion* motion = nullptr);

// Page under `pt` (window pixels), or -1. The smart capsule answers with its page only after it has
// expanded, which is what makes the collapsed "2 / 4" a toggle instead of a dead label.
int PagerHitTest(const RECT& area, int count, const std::wstring& style, int active, POINT pt,
                 float scale, bool hovered);


}  // namespace tt
