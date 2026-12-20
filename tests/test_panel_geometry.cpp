// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "common/PanelGeometry.h"

#include "TestHarness.h"

using namespace tt;

namespace {

RECT Work() { return RECT{0, 0, 1920, 1032}; }
RECT Bar() { return RECT{0, 1032, 1920, 1080}; }

int CentreX(const RECT& r) { return (r.left + r.right) / 2; }

}  // namespace

TEST(PanelIsCentredOnItsIcon) {
  const POINT icon{1000, 1056};
  const RECT panel = PanelRectFor(icon, 240, 200, Work(), Bar(), BarEdge::Bottom, 96);
  CHECK_EQ(CentreX(panel), 1000);
  // The gap to the taskbar is what it wants to be; the work-area margin wins when it is tighter.
  CHECK(panel.bottom <= 1032 - ScaleForDpi(6, 96));
  CHECK(panel.bottom <= 1032 - 8);
}

TEST(PanelStaysCentredWhenTheWidthChanges) {
  const POINT icon{1000, 1056};
  const RECT narrow = PanelRectFor(icon, 220, 200, Work(), Bar(), BarEdge::Bottom, 96);
  const RECT wide = PanelRectFor(icon, 520, 200, Work(), Bar(), BarEdge::Bottom, 96);
  CHECK_EQ(CentreX(narrow), 1000);
  CHECK_EQ(CentreX(wide), 1000);
  CHECK_EQ(wide.right - wide.left, 520);
}

TEST(PanelKeepsItscentWhenItGrowsNearTheRightEdge) {
  // An icon close to the screen edge: the panel stops at the margin, but it is still the width the
  // caller asked for - nothing is sliced off.
  const POINT icon{1880, 1056};
  const RECT panel = PanelRectFor(icon, 320, 200, Work(), Bar(), BarEdge::Bottom, 96);
  CHECK_EQ(panel.right - panel.left, 320);
  CHECK(panel.right <= 1920 - 8);
  CHECK(panel.left >= 8);
}

TEST(PanelSitsAboveTheTaskbarAndInsideTheWorkArea) {
  const POINT icon{960, 1056};
  const RECT panel = PanelRectFor(icon, 240, 600, Work(), Bar(), BarEdge::Bottom, 96);
  CHECK(panel.bottom <= 1032 - 6);
  CHECK(panel.top >= 8);
}

TEST(PanelHangsBelowATopTaskbar) {
  const RECT bar{0, 0, 1920, 48};
  const RECT work{0, 48, 1920, 1080};
  const POINT icon{960, 24};
  const RECT panel = PanelRectFor(icon, 240, 200, work, bar, BarEdge::Top, 96);
  CHECK(panel.top >= 48 + 6);
  CHECK_EQ(CentreX(panel), 960);
}

TEST(PanelScalesItsMarginsWithDpi) {
  const POINT icon{1400, 1400};
  const RECT work{0, 0, 2560, 1376};
  const RECT bar{0, 1376, 2560, 1440};
  const RECT panel = PanelRectFor(icon, 300, 200, work, bar, BarEdge::Bottom, 144);
  // At 144 DPI the work-area margin is 12 physical pixels, which is looser than the 9 pixel gap
  // to the bar, so the margin is what the panel ends up against.
  CHECK_EQ(panel.bottom, 1376 - ScaleForDpi(8, 144));
  CHECK_EQ(CentreX(panel), 1400);
}
