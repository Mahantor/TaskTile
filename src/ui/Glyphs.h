// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
// Vector glyphs drawn with Direct2D. A 24x24 design grid, scaled to any box, stroked with
// round caps so they stay crisp at every DPI.
#pragma once

#include "ui/Gfx.h"

#include <d2d1.h>

namespace tt {

enum class Glyph {
  None,
  Sliders,   // General
  Grid,      // Launcher
  Contrast,  // Appearance
  Motion,    // Animation
  Move,      // Position
  Bolt,      // Performance
  Info,      // About
  Folder,
  Power,
  Refresh,
  Trash,
  Droplet,
  ChevronRight,
  ChevronLeft,
  ChevronDown,
  Plus,
  Minus,
  Check,
  Reset,   // restore defaults
  // The sidebar set (style D): a cleaner family of its own so the nav rail can change without
  // disturbing the button glyphs that share the older names.
  Tune,    // General
  Panel,   // Launcher
  Curve,   // Animation
  Tiles,   // Applications
};

void DrawGlyph(ID2D1RenderTarget* rt, Glyph glyph, const D2D1_RECT_F& box, const ColorF& color,
               float strokeWidth = 1.7f);

}  // namespace tt
