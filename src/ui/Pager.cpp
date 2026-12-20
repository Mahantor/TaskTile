// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "ui/Pager.h"

#include "platform/Theme.h"
#include "ui/Gfx.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>

namespace tt {
namespace {

const PagerStyleInfo kStyles[] = {
    {L"A", L"Orbs", L"Soft dots; the active one swells"},
    {L"B", L"Track", L"A sliding thumb on a thin track"},
    {L"D", L"Capsule dots", L"Glass capsule holding the dots"},
    {L"E", L"Segments", L"One pill split into cells"},
    {L"G", L"Liquid lens", L"A drop of accent that grows on the bead"},
    {L"J", L"Beads on a thread", L"Beads threaded on an accent line"},
    {L"3", L"Orbit map", L"Rings on a hairline; the active one orbits"},
    // The shipped look for screens: glass beads that float above the shutter, detached from it.
    {L"O", L"Glass orbs", L"Shiny glass beads floating clear of the shutter"},
};

struct Layout {
  std::vector<RECT> slots;
  RECT body{};
};

float S(float v, float s) { return v * s; }

D2D1_RECT_F RF(const RECT& r) {
  return D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                     static_cast<float>(r.right), static_cast<float>(r.bottom));
}

D2D1_RECT_F RoundBox(float cx, float cy, float w, float h) {
  return D2D1::RectF(cx - w / 2.0f, cy - h / 2.0f, cx + w / 2.0f, cy + h / 2.0f);
}

void Circle(ID2D1RenderTarget* rt, float cx, float cy, float d, const ColorF& color) {
  FillRoundRect(rt, RoundBox(cx, cy, d, d), d / 2.0f, color);
}

void Ring(ID2D1RenderTarget* rt, float cx, float cy, float d, const ColorF& color, float width) {
  StrokeRoundRect(rt, RoundBox(cx, cy, d, d), d / 2.0f, color, width);
}

// A soft top light on a filled shape: the cheap gloss that makes the accent read as glass.
void Glassy(ID2D1RenderTarget* rt, const D2D1_RECT_F& box, float radius, const ColorF& base) {
  FillRoundRect(rt, box, radius, base);
  const D2D1_RECT_F top = D2D1::RectF(box.left, box.top, box.right, (box.top + box.bottom) / 2.0f);
  FillRoundRect(rt, top, radius, SetAlpha(ColorF{1, 1, 1, 1}, 0.10f));
}

float CenterX(const RECT& r) { return (static_cast<float>(r.left) + static_cast<float>(r.right)) / 2.0f; }
float CenterY(const RECT& r) { return (static_cast<float>(r.top) + static_cast<float>(r.bottom)) / 2.0f; }

RECT Box(float cx, float cy, float w, float h) {
  return RECT{static_cast<LONG>(std::lround(cx - w / 2.0f)), static_cast<LONG>(std::lround(cy - h / 2.0f)),
              static_cast<LONG>(std::lround(cx + w / 2.0f)), static_cast<LONG>(std::lround(cy + h / 2.0f))};
}

// Uniform slots: one per page, side by side, centred in the area.


Layout BuildLayout(const RECT& area, int count, const std::wstring& id, int active, float s,
                   bool hovered) {
  Layout l;
  const float cx = (static_cast<float>(area.left) + static_cast<float>(area.right)) / 2.0f;
  const float cy = (static_cast<float>(area.top) + static_cast<float>(area.bottom)) / 2.0f;
  const float avail = static_cast<float>(area.right - area.left) - S(10.0f, s);

  auto spread = [&](float w, float h, float gap) {
    float total = count * S(w, s) + (count - 1) * S(gap, s);
    const float scale = total > avail && total > 0.0f ? avail / total : 1.0f;
    total *= scale;
    float x = cx - total / 2.0f + (S(w, s) * scale) / 2.0f;
    l.slots.clear();
    for (int i = 0; i < count; ++i) {
      l.slots.push_back(Box(x, cy, S(w, s) * scale, S(h, s)));
      x += (S(w, s) + S(gap, s)) * scale;
    }
  };

  if (id == L"A") {
    spread(15.0f, 22.0f, 8.0f);
    l.body = Box(cx, cy, (l.slots.empty() ? 0 : static_cast<float>(l.slots.back().right - l.slots.front().left)), S(26.0f, s));
  } else if (id == L"B" || id == L"F") {
    // A fixed rail width at the preview's scale is wider than the card: the body (and the rail the
    // paint derives from it) has to shrink to what the area can hold, or both rounded ends are
    // sliced off by the card's clip.
    const float w = S(id == L"B" ? 132.0f : 120.0f, s);
    const float bodyW = std::min(w, std::max(S(24.0f, s), avail - S(6.0f, s)));
    l.body = Box(cx, cy, bodyW, S(id == L"B" ? 25.0f : 26.0f, s));
    const float step = static_cast<float>(l.body.right - l.body.left) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
      l.slots.push_back(RECT{l.body.left + static_cast<LONG>(std::floor(i * step)),
                             l.body.top, l.body.left + static_cast<LONG>(std::ceil((i + 1) * step)),
                             l.body.bottom});
    }
  } else if (id == L"C") {
    spread(14.0f, 20.0f, 7.0f);
    l.body = Box(cx, cy, (l.slots.empty() ? 0 : static_cast<float>(l.slots.back().right - l.slots.front().left) + S(12.0f, s)), S(22.0f, s));
  } else if (id == L"D") {
    spread(11.0f, 22.0f, 7.0f);
    l.body = Box(cx, cy, (l.slots.empty() ? 0 : static_cast<float>(l.slots.back().right - l.slots.front().left) + S(22.0f, s)), S(26.0f, s));
  } else if (id == L"E") {
    l.body = Box(cx, cy, S(30.0f * count + 4.0f, s), S(16.0f, s));
    const float step = static_cast<float>(l.body.right - l.body.left) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
      l.slots.push_back(RECT{l.body.left + static_cast<LONG>(std::floor(i * step)),
                             l.body.top, l.body.left + static_cast<LONG>(std::ceil((i + 1) * step)),
                             l.body.bottom});
    }
  } else if (id == L"G" || id == L"J" || id == L"K") {
    const float w = id == L"G" ? 16.0f : (id == L"J" ? 18.0f : 31.0f);
    const float h = id == L"G" ? 30.0f : (id == L"J" ? 28.0f : 26.0f);
    spread(w, h, id == L"K" ? 3.0f : 6.0f);
    l.body = Box(cx, cy, (l.slots.empty() ? 0 : static_cast<float>(l.slots.back().right - l.slots.front().left)), S(h, s));
  } else if (id == L"I") {
    // Inactive ticks are narrow, the active pill is wide enough to hold its number.
    const float activeW = 42.0f;
    const float tickW = 9.0f;
    const float gap = 6.0f;
    float total = activeW + (count - 1) * (tickW + gap);
    const float scale = total > avail ? avail / total : 1.0f;
    total *= scale;
    float x = cx - total / 2.0f;
    for (int i = 0; i < count; ++i) {
      const float w = (i == active ? activeW : tickW) * scale;
      l.slots.push_back(Box(x + w / 2.0f, cy, w, S(22.0f, s)));
      x += w + S(gap, s) * scale;
    }
    l.body = Box(cx, cy, total + S(12.0f, s), S(30.0f, s));
  } else if (id == L"L") {
    const float numberW = S(46.0f, s);
    if (!hovered) {
      l.body = Box(cx, cy, S(58.0f, s), S(26.0f, s));
      l.slots.push_back(l.body);
    } else {
      const float pipW = 14.0f;
      const float gap = 4.0f;
      float total = numberW / s + count * pipW + (count - 1) * gap;
      const float scale = total * s > avail ? avail / (total * s) : 1.0f;
      total *= scale;
      float x = cx - total * s / 2.0f;
      l.body = Box(x + total * s / 2.0f, cy, total * s, S(26.0f, s));
      x += S(50.0f, s) * scale;
      for (int i = 0; i < count; ++i) {
        l.slots.push_back(Box(x + S(pipW, s) * scale / 2.0f, cy, S(pipW, s) * scale, S(22.0f, s)));
        x += (S(pipW, s) + S(gap, s)) * scale;
      }
    }
  } else if (id == L"2") {
    l.body = Box(cx, cy, S(142.0f, s), S(30.0f, s));
    const float step = static_cast<float>(l.body.right - l.body.left) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
      l.slots.push_back(RECT{l.body.left + static_cast<LONG>(std::floor(i * step)),
                             l.body.top, l.body.left + static_cast<LONG>(std::ceil((i + 1) * step)),
                             l.body.bottom});
    }
  } else if (id == L"3") {
    // A ring needs more room than a dot, so the step follows the count.
    float step = 38.0f;
    if (count * step * s > avail) step = avail / (s * std::max(1, count));
    l.body = Box(cx, cy, S(step * count, s), S(34.0f, s));
    float x = cx - S(step, s) * static_cast<float>(count - 1) / 2.0f;
    for (int i = 0; i < count; ++i) {
      l.slots.push_back(Box(x, cy, S(std::min(step, 30.0f), s), S(34.0f, s)));
      x += S(step, s);
    }
  } else if (id == L"5") {
    spread(29.0f, 26.0f, 1.0f);
    l.body = Box(cx, cy, (l.slots.empty() ? 0 : static_cast<float>(l.slots.back().right - l.slots.front().left) + S(8.0f, s)), S(32.0f, s));
  } else if (id == L"O") {
    // Detached beads: a wide gap and no rail, so the row reads as glass floating above the shutter.
    spread(15.0f, 26.0f, 13.0f);
    l.body = Box(cx, cy, (l.slots.empty() ? 0 : static_cast<float>(l.slots.back().right - l.slots.front().left)),
                 S(26.0f, s));
  } else {   // "7"
    l.body = Box(cx, cy, S(150.0f, s), S(26.0f, s));
    const float step = static_cast<float>(l.body.right - l.body.left) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
      l.slots.push_back(RECT{l.body.left + static_cast<LONG>(std::floor(i * step)),
                             l.body.top, l.body.left + static_cast<LONG>(std::ceil((i + 1) * step)),
                             l.body.bottom});
    }
  }
  return l;
}

std::wstring CountText(int active, int count) {
  return std::to_wstring(active + 1) + L" / " + std::to_wstring(count);
}

}  // namespace

int PagerStyleCount() { return static_cast<int>(sizeof(kStyles) / sizeof(kStyles[0])); }

const PagerStyleInfo& PagerStyleAt(int index) {
  const int n = PagerStyleCount();
  return kStyles[std::clamp(index, 0, n - 1)];
}

int PagerStyleIndex(const std::wstring& id) {
  for (int i = 0; i < PagerStyleCount(); ++i) {
    if (id == kStyles[i].id) return i;
  }
  return -1;
}

std::wstring PagerStyleLabel(const std::wstring& id) {
  const int index = PagerStyleIndex(id);
  if (index < 0) return id;
  return std::wstring(kStyles[index].id) + L" · " + kStyles[index].name;
}

std::vector<RECT> PagerSlots(const RECT& area, int count, const std::wstring& style, int active,
                             float scale, bool hovered) {
  if (count <= 0) return {};
  return BuildLayout(area, count, style, std::clamp(active, 0, count - 1), scale, hovered).slots;
}

int PagerHitTest(const RECT& area, int count, const std::wstring& style, int active, POINT pt,
                 float scale, bool hovered) {
  if (count <= 0) return -1;
  const std::vector<RECT> slots = PagerSlots(area, count, style, active, scale, hovered);
  if (slots.empty()) return -1;
  for (size_t i = 0; i < slots.size(); ++i) {
    const RECT& r = slots[i];
    if (pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom) {
      return static_cast<int>(i);
    }
  }
  // A bead is only a few pixels across and sits in a much taller band, so a click that lands on
  // the strip but between two beads belongs to the nearer one; a near miss must still switch.
  const int stripLeft = static_cast<int>(area.left);
  const int stripRight = static_cast<int>(area.right);
  const int px = std::clamp(static_cast<int>(pt.x), stripLeft, stripRight - 1);
  int nearest = 0;
  int bestGap = -1;
  for (size_t i = 0; i < slots.size(); ++i) {
    const int gap = std::abs(px - (slots[i].left + slots[i].right) / 2);
    if (bestGap < 0 || gap < bestGap) {
      bestGap = gap;
      nearest = static_cast<int>(i);
    }
  }
  return nearest;
}

void DrawPager(ID2D1RenderTarget* rt, const RECT& area, int count, int active,
               const std::wstring& style, float scale, bool dark, bool hovered, int hoverIndex,
               unsigned beadRgb, const PagerMotion* motion) {
  if (rt != nullptr) rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  if (rt == nullptr || count <= 1) return;
  const float s = scale;
  active = std::clamp(active, 0, count - 1);
  const Layout l = BuildLayout(area, count, style, active, s, hovered);
  if (l.slots.empty()) return;
  // The shutter is a layered window, so Windows hit-tests it through the pixel alpha: the empty
  // space around the beads was click-through and clicks "on the dots" fell to the desktop. One
  // alpha step over the strip makes the whole band land on this window while staying invisible.
  ComPtr<ID2D1SolidColorBrush> hit;
  if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f / 255.0f),
                                          hit.GetAddressOf()))) {
    rt->FillRectangle(D2D1::RectF(static_cast<float>(area.left), static_cast<float>(area.top),
                                  static_cast<float>(area.right), static_cast<float>(area.bottom)),
                      hit.Get());
  }

  const unsigned accentRgb =
      beadRgb != 0 ? (beadRgb & 0xFFFFFFu) : Theme::Instance().Accent();
  const ColorF accent = Rgba(accentRgb, 1.0f);
  const ColorF text = Rgba(dark ? 0xF2F4F8u : 0x14161Bu, 1.0f);
  const ColorF muted = SetAlpha(text, dark ? 0.46f : 0.38f);
  const ColorF glass = SetAlpha(dark ? ColorF{1, 1, 1, 1} : ColorF{0.05f, 0.06f, 0.08f, 1},
                                dark ? 0.10f : 0.06f);
  const ColorF rim = SetAlpha(dark ? ColorF{1, 1, 1, 1} : ColorF{0, 0, 0, 1}, dark ? 0.14f : 0.10f);
  IDWriteTextFormat* number = Gfx::Format(8.5f * s, 700, 1);
  const float cy = CenterY(l.body);
  const float cx = CenterX(l.body);
  const float frac = count > 1 ? static_cast<float>(active) / static_cast<float>(count - 1) : 0.0f;
  const bool hot = hovered || hoverIndex == active;

  // A bead handing over to another: the lit mark glides along the strip from the slot it left to
  // the active one. Everything else stays put - only the mark moves - and while it is between two
  // slots neither of them is drawn lit on its own: the mark itself is the lit bead, wherever it is.
  float markX = CenterX(l.slots[active]);
  float markFrac = frac;
  float swell = 0.0f;       // 0..1..0 between the slots: a slight bulge, like a drop in flight
  bool travelling = false;
  int fromSlot = active;    // slot the mark left; meaningful while travelling
  float travelT = 1.0f;     // eased 0..1 progress of the handover
  if (motion != nullptr && motion->from != motion->to && count > 1) {
    const float t = std::clamp(motion->t, 0.0f, 1.0f);
    const int f = std::clamp(motion->from, 0, count - 1);
    if (f != active && t < 1.0f) {
      fromSlot = f;
      travelT = t;
      const float x0 = CenterX(l.slots[f]);
      markX = x0 + (CenterX(l.slots[active]) - x0) * t;
      const float span = static_cast<float>(count - 1);
      markFrac = (static_cast<float>(f) + static_cast<float>(active - f) * t) / span;
      swell = std::clamp(motion->arc, 0.0f, 1.0f);
      travelling = true;
    }
  }
  // Styles that paint a filled cell (E, I, K, 5, L-hover) move that fill on the same clock: the
  // rounded rect starts exactly on the slot it left and lands on the active one.
  const auto rectLerp = [](const RECT& a, const RECT& b, float t) {
    return D2D1::RectF(a.left + (b.left - a.left) * t, a.top + (b.top - a.top) * t,
                       a.right + (b.right - a.right) * t, a.bottom + (b.bottom - a.bottom) * t);
  };
  const D2D1_RECT_F markRect =
      travelling ? rectLerp(l.slots[fromSlot], l.slots[active], travelT) : RF(l.slots[active]);

  if (style == L"A") {
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;   // the lit bead is drawn below, on the mark's spot
      Circle(rt, CenterX(l.slots[i]), cy, S(9.0f, s), muted);
    }
    const float d = S(20.0f, s) * (hot ? 1.06f : 1.0f) * (1.0f + 0.10f * swell);
    DrawSoftGlow(rt, RoundBox(markX, cy, d, d), d / 2.0f, S(4.0f, s), SetAlpha(accent, 0.35f), 3);
    Glassy(rt, RoundBox(markX, cy, d, d), d / 2.0f, accent);
  } else if (style == L"B") {
    // The bar is centred and never wider than the room it is given: the card preview feeds it a
    // scale tuned to the cell, so a fixed S(132) grew past the card and both rounded ends were
    // sliced off by the preview clip. Keep a margin so the caps stay inside.
    const float room = static_cast<float>(l.body.right - l.body.left) - S(16.0f, s);
    const float trackW = std::min(S(132.0f, s), std::max(S(24.0f, s), room));
    const D2D1_RECT_F track = RoundBox(cx, cy, trackW, S(7.0f, s));
    FillRoundRect(rt, track, S(3.5f, s), glass);
    StrokeRoundRect(rt, track, S(3.5f, s), rim, 1.0f);
    const float thumbW = S(26.0f, s);
    const float x = track.left + thumbW * 0.5f + (trackW - thumbW) * markFrac;
    FillRoundRect(rt, D2D1::RectF(track.left, track.top, x, track.bottom), S(3.5f, s),
                  SetAlpha(accent, 0.55f));
    const D2D1_RECT_F thumb = RoundBox(x, cy, thumbW, S(9.0f, s));
    Glassy(rt, thumb, S(4.5f, s), accent);
  } else if (style == L"C") {
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;
      FillRoundRect(rt, RoundBox(CenterX(l.slots[i]), cy, S(13.0f, s), S(5.0f, s)), S(2.5f, s),
                    muted);
    }
    const float w = S(24.0f, s) * (1.0f + 0.10f * swell);
    FillRoundRect(rt, RoundBox(markX, cy, w, S(7.0f, s)), S(3.5f, s), accent);
  } else if (style == L"D") {
    FillRoundRect(rt, RF(l.body), (l.body.bottom - l.body.top) / 2.0f, glass);
    StrokeRoundRect(rt, RF(l.body), (l.body.bottom - l.body.top) / 2.0f, rim, 1.0f);
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;
      Circle(rt, CenterX(l.slots[i]), cy, S(8.0f, s), muted);
    }
    const float d = S(17.0f, s) * (1.0f + 0.10f * swell);
    Glassy(rt, RoundBox(markX, cy, d, d), d / 2.0f, accent);
  } else if (style == L"E") {
    const D2D1_RECT_F pill = RF(l.body);
    FillRoundRect(rt, pill, S(8.0f, s), glass);
    StrokeRoundRect(rt, pill, S(8.0f, s), rim, 1.0f);
    const D2D1_RECT_F cell = markRect;
    Glassy(rt, D2D1::RectF(cell.left + 1, cell.top + 1, cell.right - 1, cell.bottom - 1),
           S(7.0f, s), accent);
    for (int i = 0; i < count - 1; ++i) {
      const float x = static_cast<float>(l.slots[i].right);
      FillRoundRect(rt, D2D1::RectF(x - 0.5f, pill.top + S(4.0f, s), x + 0.5f,
                                    pill.bottom - S(4.0f, s)),
                    0.5f, rim);
    }
  } else if (style == L"F") {
    const D2D1_RECT_F rail = RoundBox(cx, cy, S(120.0f, s), S(4.0f, s));
    FillRoundRect(rt, rail, S(2.0f, s), glass);
    const float x = l.body.left + S(8.0f, s) + (S(120.0f, s) - S(16.0f, s)) * markFrac;
    FillRoundRect(rt, D2D1::RectF(rail.left, rail.top, x, rail.bottom), S(2.0f, s), accent);
    DrawSoftGlow(rt, RoundBox(x, cy, S(12.0f, s), S(12.0f, s)), S(6.0f, s), S(5.0f, s),
                 SetAlpha(accent, 0.35f), 3);
    Circle(rt, x, cy, S(11.0f, s), accent);
    Circle(rt, x - S(1.5f, s), cy - S(2.0f, s), S(3.0f, s), SetAlpha(ColorF{1, 1, 1, 1}, 0.5f));
  } else if (style == L"G") {
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;
      const float x = CenterX(l.slots[i]);
      Circle(rt, x, cy, S(7.0f, s), muted);
      Circle(rt, x - S(1.5f, s), cy - S(1.5f, s), S(2.0f, s), SetAlpha(ColorF{1, 1, 1, 1}, 0.18f));
    }
    const float d = S(26.0f, s) * (hot ? 1.05f : 1.0f) * (1.0f + 0.10f * swell);
    DrawSoftGlow(rt, RoundBox(markX, cy, d, d), d / 2.0f, S(5.0f, s), SetAlpha(accent, 0.35f), 4);
    Glassy(rt, RoundBox(markX, cy, d, d), d / 2.0f, accent);
    Circle(rt, markX - d * 0.16f, cy - d * 0.18f, d * 0.26f, SetAlpha(ColorF{1, 1, 1, 1}, 0.55f));
  } else if (style == L"I") {
    FillRoundRect(rt, RF(l.body), S(15.0f, s), glass);
    StrokeRoundRect(rt, RF(l.body), S(15.0f, s), rim, 1.0f);
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;   // covered by the accent pill below
      const D2D1_RECT_F pill = RF(l.slots[i]);
      FillRoundRect(rt, D2D1::RectF(pill.left + 1, pill.top + S(3.0f, s), pill.right - 1,
                                    pill.bottom - S(3.0f, s)),
                    S(3.0f, s), muted);
    }
    // In this style the active slot is wider than the ticks (the pill holds its number), so the
    // layout itself changes with `active`: the leaving pill has to be read from the old layout,
    // otherwise the accent would slide from a narrow tick instead of from the wide pill on screen.
    D2D1_RECT_F pill = RF(l.slots[active]);
    Layout oldLayout;
    if (travelling) {
      oldLayout = BuildLayout(area, count, style, fromSlot, s, hovered);
      pill = rectLerp(oldLayout.slots[fromSlot], l.slots[active], travelT);
    }
    FillRoundRect(rt, pill, (pill.bottom - pill.top) / 2.0f, accent);
    // One number rides inside the pill and flips at the halfway point. Two fixed labels fading past
    // each other read as a ghost "1 2" pair on the pill at mid-flight.
    const ColorF ink = SetAlpha(ColorF{1, 1, 1, 1}, 0.95f);
    const int shown = travelling && travelT < 0.5f ? fromSlot : active;
    DrawLabel(rt, std::to_wstring(shown + 1), number,
              D2D1::RectF(pill.left, pill.top - S(1.0f, s), pill.right, pill.bottom), ink);
  } else if (style == L"J") {
    const float left = l.body.left + S(8.0f, s);
    const float right = l.body.right - S(8.0f, s);
    FillRoundRect(rt, D2D1::RectF(left, cy - S(1.0f, s), right, cy + S(1.0f, s)), S(1.0f, s),
                  glass);
    // The accent thread runs to the bead itself, so it chases the travelling bead across the strip.
    FillRoundRect(rt, D2D1::RectF(left, cy - S(1.0f, s), markX, cy + S(1.0f, s)), S(1.0f, s),
                  accent);
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;
      const float x = CenterX(l.slots[i]);
      Circle(rt, x, cy, S(9.0f, s), SetAlpha(dark ? ColorF{1, 1, 1, 1} : ColorF{0, 0, 0, 1},
                                             dark ? 0.22f : 0.16f));
    }
    const float jd = S(17.0f, s) * (1.0f + 0.10f * swell);
    DrawSoftGlow(rt, RoundBox(markX, cy, S(18.0f, s), S(18.0f, s)), S(9.0f, s), S(4.0f, s),
                 SetAlpha(accent, 0.4f), 3);
    Glassy(rt, RoundBox(markX, cy, jd, jd), jd / 2.0f, accent);
  } else if (style == L"O") {
    // A glass bead per screen: a clear sphere with a rim light and a specular dot; the active one is
    // bigger, filled with accent glass and glowing softly, so it reads without any rail.
    const float od = S(17.0f, s) * (hot ? 1.05f : 1.0f) * (1.0f + 0.10f * swell);
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;
      const float x = CenterX(l.slots[i]);
      const bool nearIt = hoverIndex == i;
      const float d = S(12.0f, s) * (nearIt ? 1.14f : 1.0f);
      Circle(rt, x, cy, d, glass);
      Ring(rt, x, cy, d, SetAlpha(dark ? ColorF{1, 1, 1, 1} : ColorF{0, 0, 0, 1},
                                  (dark ? 0.20f : 0.16f) + (nearIt ? 0.16f : 0.0f)),
           std::max(1.0f, S(1.0f, s)));
      Circle(rt, x - d * 0.19f, cy - d * 0.23f, d * 0.26f, SetAlpha(ColorF{1, 1, 1, 1}, dark ? 0.34f : 0.5f));
    }
    DrawSoftGlow(rt, RoundBox(markX, cy, od * 1.25f, od * 1.25f), od / 2.0f, S(5.0f, s),
                 SetAlpha(accent, 0.42f), 4);
    Circle(rt, markX, cy, od, SetAlpha(accent, 0.92f));
    Circle(rt, markX - od * 0.06f, cy - od * 0.12f, od * 0.62f, SetAlpha(ColorF{1, 1, 1, 1}, 0.16f));
    Circle(rt, markX - od * 0.20f, cy - od * 0.24f, od * 0.26f, SetAlpha(ColorF{1, 1, 1, 1}, 0.55f));
    Ring(rt, markX, cy, od, SetAlpha(accent, 0.85f), std::max(1.0f, S(1.1f, s)));
  } else if (style == L"K") {
    for (int i = 0; i < count; ++i) {
      if (i == active && !travelling) continue;   // the lit pebble is drawn at the mark below
      const D2D1_RECT_F pebble = RF(l.slots[i]);
      FillRoundRect(rt, pebble, S(9.0f, s), glass);
      StrokeRoundRect(rt, pebble, S(9.0f, s), rim, 1.0f);
      DrawLabel(rt, std::to_wstring(i + 1), number,
                D2D1::RectF(pebble.left, pebble.top + S(1.0f, s), pebble.right, pebble.bottom),
                muted);
    }
    // The accent pebble glides over the glass row from its old slot to the new one.
    const D2D1_RECT_F lit = markRect;
    DrawSoftGlow(rt, lit, S(9.0f, s), S(5.0f, s), SetAlpha(accent, 0.32f), 4);
    FillRoundRect(rt, lit, S(9.0f, s), accent);
    const ColorF ink = SetAlpha(ColorF{1, 1, 1, 1}, 0.95f);
    if (travelling) {
      const D2D1_RECT_F left = RF(l.slots[fromSlot]);
      DrawLabel(rt, std::to_wstring(fromSlot + 1), number,
                D2D1::RectF(left.left, left.top + S(1.0f, s), left.right, left.bottom),
                SetAlpha(ink, 1.0f - travelT));
    }
    const D2D1_RECT_F here = RF(l.slots[active]);
    DrawLabel(rt, std::to_wstring(active + 1), number,
              D2D1::RectF(here.left, here.top + S(1.0f, s), here.right, here.bottom),
              travelling ? SetAlpha(ink, 0.35f + 0.65f * travelT) : ink);
  } else if (style == L"L") {
    const D2D1_RECT_F capsule = RF(l.body);
    if (!hovered) {
      FillRoundRect(rt, capsule, (capsule.bottom - capsule.top) / 2.0f, glass);
      StrokeRoundRect(rt, capsule, (capsule.bottom - capsule.top) / 2.0f, rim, 1.0f);
      Circle(rt, capsule.left + S(13.0f, s), cy, S(5.0f, s), accent);
      IDWriteTextFormat* numberSmall = Gfx::Format(9.0f * s, 600, 1);
      const D2D1_RECT_F textRect = D2D1::RectF(capsule.left + S(20.0f, s), capsule.top,
                                               capsule.right - S(6.0f, s), capsule.bottom);
      if (travelling && motion != nullptr) {
        // The counter rolls like an odometer on the same clock, in two short phases so only one
        // value is ever on screen: the old "1 / 3" leaves in the first half (up for a later
        // screen, down for an earlier one), the new one rises in the second. Overlapping both
        // through the whole flight read as doubled text in the mid frame.
        const float dir = active > fromSlot ? 1.0f : -1.0f;
        // The roll distance is just over half the capsule: at the swap the leaving value is already
        // half out through the top and the arriving one is already peeking in at the bottom, so
        // the capsule never goes blank between the two (an 0.95h throw did).
        const float d = (capsule.bottom - capsule.top) * 0.55f;
        rt->PushAxisAlignedClip(capsule, D2D1_ANTIALIAS_MODE_ALIASED);
        if (travelT < 0.5f) {
          const float k = travelT / 0.5f;
          const float y = -d * dir * k;
          DrawLabel(rt, CountText(fromSlot, count), numberSmall,
                    D2D1::RectF(textRect.left, textRect.top + y, textRect.right,
                                textRect.bottom + y),
                    SetAlpha(text, 0.9f * (1.0f - k)));
        } else {
          const float k = (travelT - 0.5f) / 0.5f;
          const float y = d * dir * (1.0f - k);
          DrawLabel(rt, CountText(active, count), numberSmall,
                    D2D1::RectF(textRect.left, textRect.top + y, textRect.right,
                                textRect.bottom + y),
                    SetAlpha(text, 0.9f * k));
        }
        rt->PopAxisAlignedClip();
      } else {
        DrawLabel(rt, CountText(active, count), numberSmall, textRect, SetAlpha(text, 0.9f));
      }
    } else {
      FillRoundRect(rt, capsule, (capsule.bottom - capsule.top) / 2.0f, glass);
      StrokeRoundRect(rt, capsule, (capsule.bottom - capsule.top) / 2.0f, rim, 1.0f);
      IDWriteTextFormat* numberSmall = Gfx::Format(9.0f * s, 600, 1);
      DrawLabel(rt, CountText(active, count), numberSmall,
                D2D1::RectF(capsule.left + S(6.0f, s), capsule.top, capsule.left + S(46.0f, s),
                            capsule.bottom),
                SetAlpha(text, 0.85f));
      for (int i = 0; i < count; ++i) {
        if (i == active && !travelling) continue;   // the glass bead is drawn at the mark below
        Circle(rt, CenterX(l.slots[i]), cy, S(6.0f, s), muted);
      }
      const float ld = S(17.0f, s) * (1.0f + 0.10f * swell);
      Glassy(rt, RoundBox(markX, cy, ld, ld), S(8.5f, s), accent);
    }
  } else if (style == L"2") {
    const D2D1_RECT_F bar = RoundBox(cx, cy, S(142.0f, s), S(7.0f, s));
    // Six stops read as a spectrum without needing a gradient brush.
    const unsigned stops[] = {accentRgb, 0x7C5CFFu, 0x3FA9FFu, 0x2ED3C6u, 0xF2B33Du, accentRgb};
    const int pieces = 6;
    const float pieceW = (bar.right - bar.left) / pieces;
    for (int i = 0; i < pieces; ++i) {
      const ColorF c = Rgba(stops[i], 0.85f);
      const D2D1_RECT_F piece = D2D1::RectF(bar.left + i * pieceW, bar.top,
                                           bar.left + (i + 1) * pieceW + 1.0f, bar.bottom);
      FillRoundRect(rt, piece, i == 0 || i == pieces - 1 ? S(3.5f, s) : 0.0f, c);
    }
    const float x = bar.left + S(3.5f, s) + (bar.right - bar.left - S(7.0f, s)) * markFrac;
    DrawSoftGlow(rt, RoundBox(x, cy, S(18.0f, s), S(26.0f, s)), S(8.0f, s), S(6.0f, s),
                 SetAlpha(accent, 0.40f), 5);
    FillRoundRect(rt, D2D1::RectF(x - S(2.0f, s), cy - S(11.0f, s), x + S(2.0f, s),
                                  cy + S(11.0f, s)),
                  S(2.0f, s), SetAlpha(ColorF{1, 1, 1, 1}, 0.9f));
    FillRoundRect(rt, D2D1::RectF(x - S(0.8f, s), cy - S(14.0f, s), x + S(0.8f, s),
                                  cy + S(14.0f, s)),
                  S(0.8f, s), SetAlpha(ColorF{1, 1, 1, 1}, 0.55f));
  } else if (style == L"3") {
    const float left = CenterX(l.slots.front());
    const float right = CenterX(l.slots.back());
    FillRoundRect(rt, D2D1::RectF(left, cy - S(0.5f, s), right, cy + S(0.5f, s)), S(0.5f, s),
                  rim);
    for (int i = 0; i < count; ++i) {
      if (i == active) continue;
      const float x = CenterX(l.slots[i]);
      Ring(rt, x, cy, S(11.0f, s), muted, S(1.2f, s));
      Circle(rt, x, cy, S(3.0f, s), SetAlpha(muted, 0.8f));
    }
    // The lit ring is drawn last, on the mark's spot, so it rolls over the thread and its neighbours
    // on the way to the next screen instead of jumping a slot.
    const float d = S(27.0f, s) * (1.0f + 0.08f * swell);
    DrawSoftGlow(rt, RoundBox(markX, cy, d, d), d / 2.0f, S(4.0f, s), SetAlpha(accent, 0.30f), 3);
    Ring(rt, markX, cy, d, accent, S(2.0f, s));
    Circle(rt, markX, cy, S(6.0f, s), accent);
    const float angle = -0.7f;
    Circle(rt, markX + std::cos(angle) * d * 0.5f, cy + std::sin(angle) * d * 0.5f, S(4.5f, s),
           SetAlpha(ColorF{1, 1, 1, 1}, 0.95f));
  } else if (style == L"5") {
    const D2D1_RECT_F slab = RF(l.body);
    FillRoundRect(rt, slab, S(9.0f, s), glass);
    StrokeRoundRect(rt, slab, S(9.0f, s), rim, 1.0f);
    for (int i = 0; i < count; ++i) {
      const D2D1_RECT_F notch = RF(l.slots[i]);
      FillRoundRect(rt, D2D1::RectF(notch.left + S(1.5f, s), notch.top + S(3.0f, s),
                                    notch.right - S(1.5f, s), notch.bottom - S(3.0f, s)),
                    S(6.0f, s), SetAlpha(ColorF{0, 0, 0, 1}, 0.16f));
      if (i == active && !travelling) continue;   // the lit notch is drawn at the mark below
      DrawLabel(rt, std::to_wstring(i + 1), number,
                D2D1::RectF(notch.left, notch.top + S(1.0f, s), notch.right, notch.bottom), muted);
    }
    // The lit notch carries its level with it across the slab: same fill height, sliding position.
    const D2D1_RECT_F lit = markRect;
    const float fillTop = lit.bottom - (lit.bottom - lit.top) * (hot ? 0.85f : 0.7f);
    DrawSoftGlow(rt, D2D1::RectF(lit.left, fillTop, lit.right, lit.bottom), S(6.0f, s),
                 S(4.0f, s), SetAlpha(accent, 0.30f), 3);
    FillRoundRect(rt, D2D1::RectF(lit.left + S(1.5f, s), fillTop, lit.right - S(1.5f, s),
                                  lit.bottom - S(3.0f, s)),
                  S(6.0f, s), SetAlpha(accent, 0.95f));
    if (travelling) {
      const D2D1_RECT_F left = RF(l.slots[fromSlot]);
      DrawLabel(rt, std::to_wstring(fromSlot + 1), number,
                D2D1::RectF(left.left, left.top + S(1.0f, s), left.right, left.bottom),
                SetAlpha(text, 0.95f * (1.0f - travelT)));
    }
    const D2D1_RECT_F here = RF(l.slots[active]);
    DrawLabel(rt, std::to_wstring(active + 1), number,
              D2D1::RectF(here.left, here.top + S(1.0f, s), here.right, here.bottom),
              SetAlpha(text, travelling ? 0.95f * travelT : 0.95f));
  } else {   // "7"
    const D2D1_RECT_F window = RF(l.body);
    FillRoundRect(rt, window, S(8.0f, s), glass);
    StrokeRoundRect(rt, window, S(8.0f, s), rim, 1.0f);
    D2D1_RECT_F cell = RF(l.slots[active]);
    if (travelling) {
      // The clear pane slides between the two cells on the same clock as the row switch.
      const float t = std::clamp(motion->t, 0.0f, 1.0f);
      const D2D1_RECT_F from = RF(l.slots[std::clamp(motion->from, 0, count - 1)]);
      cell = D2D1::RectF(from.left + (cell.left - from.left) * t, cell.top,
                         from.right + (cell.right - from.right) * t, cell.bottom);
    }
    const float inset = S(2.5f, s);
    const D2D1_RECT_F clear = D2D1::RectF(cell.left + inset, window.top + inset,
                                          cell.right - inset, window.bottom - inset);
    FillRoundRect(rt, clear, S(6.0f, s), SetAlpha(accent, 0.16f));
    StrokeRoundRect(rt, clear, S(6.0f, s), SetAlpha(accent, 0.55f), 1.0f);
    FillRoundRect(rt, D2D1::RectF(clear.left, clear.top, clear.right, clear.top + S(4.0f, s)),
                  S(2.0f, s), SetAlpha(ColorF{1, 1, 1, 1}, 0.14f));
    for (int i = 0; i < count; ++i) {
      const RECT& slot = l.slots[i];
      DrawLabel(rt, std::to_wstring(i + 1), number,
                D2D1::RectF(static_cast<float>(slot.left), static_cast<float>(slot.top) + S(2.0f, s),
                            static_cast<float>(slot.right),
                            static_cast<float>(slot.bottom) + S(2.0f, s)),
                i == active ? SetAlpha(text, 0.95f) : muted);
    }
  }
}

}  // namespace tt
