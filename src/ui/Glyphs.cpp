// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
#include "ui/Glyphs.h"

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>

namespace tt {
namespace {

// Design grid is 24x24; every glyph maps that grid into the requested box.
struct Mapper {
  D2D1_RECT_F box;
  float scale;

  explicit Mapper(const D2D1_RECT_F& b) : box(b) {
    const float w = b.right - b.left;
    const float h = b.bottom - b.top;
    const float side = std::min(w, h);
    scale = side / 24.0f;
    // Centre the square inside the box.
    const float ox = b.left + (w - side) / 2.0f;
    const float oy = b.top + (h - side) / 2.0f;
    box = D2D1::RectF(ox, oy, ox + side, oy + side);
  }

  D2D1_POINT_2F P(float x, float y) const {
    return D2D1::Point2F(box.left + x * scale, box.top + y * scale);
  }
  float S(float v) const { return v * scale; }
};

void StrokePath(ID2D1RenderTarget* rt, ID2D1PathGeometry* geometry, const ColorF& color,
                float width) {
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush))) {
    return;
  }
  ComPtr<ID2D1StrokeStyle> style;
  const D2D1_STROKE_STYLE_PROPERTIES props(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                           D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 2.0f,
                                           D2D1_DASH_STYLE_SOLID, 0.0f);
  Gfx::D2D()->CreateStrokeStyle(&props, nullptr, 0, &style);
  rt->DrawGeometry(geometry, brush.Get(), width, style.Get());
}

void FillPath(ID2D1RenderTarget* rt, ID2D1PathGeometry* geometry, const ColorF& color) {
  ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush))) {
    return;
  }
  rt->FillGeometry(geometry, brush.Get());
}

ComPtr<ID2D1PathGeometry> NewPath() {
  ComPtr<ID2D1PathGeometry> geometry;
  Gfx::D2D()->CreatePathGeometry(&geometry);
  return geometry;
}

// Polyline helper: points are given in grid units.
class Polyline {
 public:
  explicit Polyline(const Mapper& mapper) : m_(mapper) {}

  void Move(float x, float y) {
    if (sink_ == nullptr) Begin();
    sink_->BeginFigure(m_.P(x, y), D2D1_FIGURE_BEGIN_FILLED);
    open_ = true;
  }
  void Line(float x, float y) {
    if (sink_ == nullptr) Begin();
    sink_->AddLine(m_.P(x, y));
  }
  void Close() {
    if (sink_ != nullptr && open_) {
      sink_->EndFigure(D2D1_FIGURE_END_CLOSED);
      open_ = false;
    }
  }
  void EndOpen() {
    if (sink_ != nullptr && open_) {
      sink_->EndFigure(D2D1_FIGURE_END_OPEN);
      open_ = false;
    }
  }
  ComPtr<ID2D1PathGeometry> Finish() {
    if (sink_ != nullptr) {
      EndOpen();
      sink_->Close();
      sink_.Reset();
    }
    return geometry_;
  }

 private:
  void Begin() {
    geometry_ = NewPath();
    geometry_->Open(&sink_);
  }

  const Mapper& m_;
  ComPtr<ID2D1PathGeometry> geometry_;
  ComPtr<ID2D1GeometrySink> sink_;
  bool open_ = false;
};

void DrawArrowHead(ID2D1RenderTarget* rt, const Mapper& m, float x, float y, float angleRad,
                   const ColorF& color, float stroke) {
  const float len = m.S(3.4f);
  const float spread = 0.62f;
  const D2D1_POINT_2F tip = m.P(x, y);
  const float x1 = tip.x - len * std::cos(angleRad - spread);
  const float y1 = tip.y - len * std::sin(angleRad - spread);
  const float x2 = tip.x - len * std::cos(angleRad + spread);
  const float y2 = tip.y - len * std::sin(angleRad + spread);
  ComPtr<ID2D1PathGeometry> path = NewPath();
  ComPtr<ID2D1GeometrySink> sink;
  path->Open(&sink);
  sink->BeginFigure(D2D1::Point2F(x1, y1), D2D1_FIGURE_BEGIN_FILLED);
  sink->AddLine(D2D1::Point2F(tip.x, tip.y));
  sink->AddLine(D2D1::Point2F(x2, y2));
  sink->EndFigure(D2D1_FIGURE_END_OPEN);
  sink->Close();
  StrokePath(rt, path.Get(), color, stroke);
}

}  // namespace

void DrawGlyph(ID2D1RenderTarget* rt, Glyph glyph, const D2D1_RECT_F& box, const ColorF& color,
               float strokeWidth) {
  if (rt == nullptr || glyph == Glyph::None) return;
  const Mapper m(box);
  const float stroke = std::max(1.0f, strokeWidth * m.scale * 24.0f / 24.0f);
  const float s = stroke;

  switch (glyph) {
    case Glyph::Sliders: {
      // Three rails with knobs: the universal "settings" mark.
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      for (int i = 0; i < 3; ++i) {
        const float y = 6.0f + i * 6.0f;
        sink->BeginFigure(m.P(3.0f, y), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(m.P(21.0f, y));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
      }
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 0.9f);
      const float knobX[3] = {15.0f, 9.0f, 17.0f};
      for (int i = 0; i < 3; ++i) {
        ComPtr<ID2D1SolidColorBrush> brush;
        rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
        rt->FillEllipse(D2D1::Ellipse(m.P(knobX[i], 6.0f + i * 6.0f), m.S(2.2f), m.S(2.2f)),
                        brush.Get());
      }
      break;
    }
    case Glyph::Grid: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      const float cells[2] = {3.0f, 13.0f};
      for (float y : cells) {
        for (float x : cells) {
          sink->BeginFigure(m.P(x, y), D2D1_FIGURE_BEGIN_FILLED);
          sink->AddLine(m.P(x + 8.0f, y));
          sink->AddLine(m.P(x + 8.0f, y + 8.0f));
          sink->AddLine(m.P(x, y + 8.0f));
          sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }
      }
      sink->Close();
      StrokePath(rt, path.Get(), color, s);
      break;
    }
    case Glyph::Contrast: {
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      rt->DrawEllipse(D2D1::Ellipse(m.P(12, 12), m.S(9.0f), m.S(9.0f)), brush.Get(), s);
      ComPtr<ID2D1PathGeometry> half = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      half->Open(&sink);
      sink->BeginFigure(m.P(12.0f, 3.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddArc(D2D1::ArcSegment(m.P(12.0f, 21.0f), D2D1::SizeF(m.S(9.0f), m.S(9.0f)), 0.0f,
                                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                    D2D1_ARC_SIZE_SMALL));
      sink->AddLine(m.P(12.0f, 3.0f));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      FillPath(rt, half.Get(), color);
      break;
    }
    case Glyph::Motion: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(4.0f, 5.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(12.0f, 12.0f));
      sink->AddLine(m.P(4.0f, 18.5f));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->BeginFigure(m.P(12.5f, 5.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(20.5f, 12.0f));
      sink->AddLine(m.P(12.5f, 18.5f));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      FillPath(rt, path.Get(), color);
      break;
    }
    case Glyph::Move: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(12.0f, 3.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(12.0f, 21.0f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->BeginFigure(m.P(3.0f, 12.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(21.0f, 12.0f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 0.9f);
      DrawArrowHead(rt, m, 12.0f, 3.0f, -1.5708f, color, s * 0.9f);
      DrawArrowHead(rt, m, 21.0f, 12.0f, 0.0f, color, s * 0.9f);
      DrawArrowHead(rt, m, 12.0f, 21.0f, 1.5708f, color, s * 0.9f);
      DrawArrowHead(rt, m, 3.0f, 12.0f, 3.14159f, color, s * 0.9f);
      break;
    }
    case Glyph::Bolt: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(13.5f, 2.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(5.5f, 13.5f));
      sink->AddLine(m.P(11.0f, 13.5f));
      sink->AddLine(m.P(9.5f, 21.5f));
      sink->AddLine(m.P(18.5f, 10.0f));
      sink->AddLine(m.P(13.0f, 10.0f));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      FillPath(rt, path.Get(), color);
      break;
    }
    case Glyph::Info: {
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      rt->DrawEllipse(D2D1::Ellipse(m.P(12, 12), m.S(9.0f), m.S(9.0f)), brush.Get(), s);
      rt->FillEllipse(D2D1::Ellipse(m.P(12, 7.5f), m.S(1.3f), m.S(1.3f)), brush.Get());
      ComPtr<ID2D1PathGeometry> bar = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      bar->Open(&sink);
      sink->BeginFigure(m.P(12.0f, 11.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(12.0f, 16.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, bar.Get(), color, s);
      break;
    }
    case Glyph::Folder: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(3.0f, 7.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(9.0f, 7.0f));
      sink->AddLine(m.P(11.0f, 9.5f));
      sink->AddLine(m.P(21.0f, 9.5f));
      sink->AddLine(m.P(21.0f, 19.0f));
      sink->AddLine(m.P(3.0f, 19.0f));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      StrokePath(rt, path.Get(), color, s);
      break;
    }
    case Glyph::Power: {
      ComPtr<ID2D1PathGeometry> arc = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      arc->Open(&sink);
      // The ring is open at the top: the stroke enters the gap from above, as the power mark is
      // always drawn. Going round the bottom from the left gap edge to the right one is the
      // counter-clockwise sweep here; clockwise would pick the centre above the chord instead and
      // hang the arc upside down on the end of the stroke.
      sink->BeginFigure(m.P(6.4f, 7.2f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddArc(D2D1::ArcSegment(m.P(17.6f, 7.2f), D2D1::SizeF(m.S(8.0f), m.S(8.0f)), 0.0f,
                                    D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->BeginFigure(m.P(12.0f, 3.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(12.0f, 11.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, arc.Get(), color, s);
      break;
    }
    case Glyph::Reset: {
      // "Reset all settings": the conventional counter-clockwise loop with an arrow head - the mark
      // people already know for "back to the defaults". The ring is thin-stroked and the head is a
      // filled triangle, because a stroked head disappears at 16 px.
      ComPtr<ID2D1PathGeometry> ring = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      ring->Open(&sink);
      sink->BeginFigure(m.P(13.15f, 5.50f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(12.07f, 5.40f));
      sink->AddLine(m.P(10.99f, 5.48f));
      sink->AddLine(m.P(9.93f, 5.73f));
      sink->AddLine(m.P(8.94f, 6.15f));
      sink->AddLine(m.P(8.02f, 6.73f));
      sink->AddLine(m.P(7.21f, 7.45f));
      sink->AddLine(m.P(6.54f, 8.30f));
      sink->AddLine(m.P(6.00f, 9.24f));
      sink->AddLine(m.P(5.63f, 10.26f));
      sink->AddLine(m.P(5.43f, 11.32f));
      sink->AddLine(m.P(5.41f, 12.41f));
      sink->AddLine(m.P(5.57f, 13.48f));
      sink->AddLine(m.P(5.90f, 14.51f));
      sink->AddLine(m.P(6.39f, 15.47f));
      sink->AddLine(m.P(7.03f, 16.35f));
      sink->AddLine(m.P(7.81f, 17.10f));
      sink->AddLine(m.P(8.70f, 17.72f));
      sink->AddLine(m.P(9.68f, 18.18f));
      sink->AddLine(m.P(10.72f, 18.47f));
      sink->AddLine(m.P(11.80f, 18.60f));
      sink->AddLine(m.P(12.88f, 18.54f));
      sink->AddLine(m.P(13.94f, 18.31f));
      sink->AddLine(m.P(14.94f, 17.91f));
      sink->AddLine(m.P(15.87f, 17.35f));
      sink->AddLine(m.P(16.69f, 16.64f));
      sink->AddLine(m.P(17.39f, 15.81f));
      sink->AddLine(m.P(17.94f, 14.88f));
      sink->AddLine(m.P(18.33f, 13.87f));
      sink->AddLine(m.P(18.55f, 12.81f));
      sink->AddLine(m.P(18.59f, 11.73f));
      sink->AddLine(m.P(18.46f, 10.65f));
      sink->AddLine(m.P(18.15f, 9.62f));
      sink->AddLine(m.P(17.68f, 8.64f));
      sink->AddLine(m.P(17.06f, 7.76f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, ring.Get(), color, s * 1.05f);
      ComPtr<ID2D1PathGeometry> head = NewPath();
      ComPtr<ID2D1GeometrySink> headSink;
      head->Open(&headSink);
      headSink->BeginFigure(m.P(19.65f, 6.95f), D2D1_FIGURE_BEGIN_FILLED);
      headSink->AddLine(m.P(15.57f, 5.99f));
      headSink->AddLine(m.P(15.82f, 10.17f));
      headSink->EndFigure(D2D1_FIGURE_END_CLOSED);
      headSink->Close();
      FillPath(rt, head.Get(), color);
      // Centre dot: this is what turns a plain circular arrow into "restore the default state", and
      // it keeps the mark from reading as Glyph::Refresh at a glance.
      ComPtr<ID2D1PathGeometry> dot = NewPath();
      ComPtr<ID2D1GeometrySink> dotSink;
      dot->Open(&dotSink);
      const float dotRadius = m.S(1.9f);
      const D2D1_POINT_2F centre = m.P(12.0f, 12.0f);
      dotSink->BeginFigure(D2D1::Point2F(centre.x + dotRadius, centre.y),
                           D2D1_FIGURE_BEGIN_FILLED);
      for (int i = 1; i <= 18; ++i) {
        const float angle = 6.2831853f * static_cast<float>(i) / 18.0f;
        dotSink->AddLine(D2D1::Point2F(centre.x + dotRadius * std::cos(angle),
                                       centre.y + dotRadius * std::sin(angle)));
      }
      dotSink->EndFigure(D2D1_FIGURE_END_CLOSED);
      dotSink->Close();
      FillPath(rt, dot.Get(), color);
      break;
    }

    case Glyph::Refresh: {
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      ComPtr<ID2D1PathGeometry> arc = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      arc->Open(&sink);
      sink->BeginFigure(m.P(19.5f, 12.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddArc(D2D1::ArcSegment(m.P(12.0f, 4.5f), D2D1::SizeF(m.S(7.5f), m.S(7.5f)), 0.0f,
                                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
      sink->AddArc(D2D1::ArcSegment(m.P(5.0f, 12.0f), D2D1::SizeF(m.S(7.0f), m.S(7.0f)), 0.0f,
                                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, arc.Get(), color, s * 0.95f);
      DrawArrowHead(rt, m, 19.5f, 12.0f, 1.5708f, color, s * 0.95f);
      break;
    }
    case Glyph::Trash: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(4.5f, 6.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(19.5f, 6.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->BeginFigure(m.P(9.5f, 6.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(9.5f, 4.0f));
      sink->AddLine(m.P(14.5f, 4.0f));
      sink->AddLine(m.P(14.5f, 6.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->BeginFigure(m.P(6.5f, 6.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(7.5f, 20.0f));
      sink->AddLine(m.P(16.5f, 20.0f));
      sink->AddLine(m.P(17.5f, 6.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 0.95f);
      break;
    }
    case Glyph::Tune: {
      // Three rails broken around hollow knobs: the settings mark, drawn lighter than Sliders.
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      const float seg[3][4] = {{4.0f, 2.9f, 11.1f, 20.0f}, {4.0f, 8.9f, 17.1f, 20.0f},
                               {4.0f, 4.1f, 13.1f, 20.0f}};
      const float railY[3] = {7.0f, 12.0f, 17.0f};
      const float knobX[3] = {9.0f, 15.0f, 10.5f};
      for (int i = 0; i < 3; ++i) {
        sink->BeginFigure(m.P(seg[i][0], railY[i]), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(m.P(seg[i][1], railY[i]));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->BeginFigure(m.P(seg[i][2], railY[i]), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(m.P(seg[i][3], railY[i]));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
      }
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 0.92f);
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      for (int i = 0; i < 3; ++i) {
        rt->DrawEllipse(D2D1::Ellipse(m.P(knobX[i], railY[i]), m.S(2.1f), m.S(2.1f)), brush.Get(),
                        s * 0.92f);
      }
      break;
    }
    case Glyph::Panel: {
      // The shutter seen head-on: a rounded panel with two rows of items.
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      rt->DrawRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(m.P(5.0f, 3.6f).x, m.P(5.0f, 3.6f).y, m.P(19.0f, 20.4f).x,
                                        m.P(19.0f, 20.4f).y),
                            m.S(3.4f), m.S(3.4f)),
          brush.Get(), s);
      rt->FillEllipse(D2D1::Ellipse(m.P(8.9f, 9.0f), m.S(1.05f), m.S(1.05f)), brush.Get());
      rt->FillEllipse(D2D1::Ellipse(m.P(8.9f, 15.0f), m.S(1.05f), m.S(1.05f)), brush.Get());
      ComPtr<ID2D1PathGeometry> rows = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      rows->Open(&sink);
      sink->BeginFigure(m.P(11.6f, 9.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(15.8f, 9.0f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->BeginFigure(m.P(11.6f, 15.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(15.8f, 15.0f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, rows.Get(), color, s * 0.92f);
      break;
    }
    case Glyph::Curve: {
      // An easing curve with its two nodes: motion, not a play button.
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(4.8f, 18.3f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddBezier(D2D1::BezierSegment(m.P(10.5f, 18.3f), m.P(9.5f, 5.7f), m.P(19.2f, 5.7f)));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 0.92f);
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      rt->DrawEllipse(D2D1::Ellipse(m.P(4.8f, 18.3f), m.S(1.9f), m.S(1.9f)), brush.Get(), s * 0.92f);
      rt->DrawEllipse(D2D1::Ellipse(m.P(19.2f, 5.7f), m.S(1.9f), m.S(1.9f)), brush.Get(), s * 0.92f);
      break;
    }
    case Glyph::Tiles: {
      // Four rounded tiles: the applications grid.
      ComPtr<ID2D1SolidColorBrush> brush;
      rt->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &brush);
      const float cells[2] = {4.0f, 13.5f};
      for (float y : cells) {
        for (float x : cells) {
          const D2D1_POINT_2F a = m.P(x, y);
          const D2D1_POINT_2F b = m.P(x + 6.5f, y + 6.5f);
          rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(a.x, a.y, b.x, b.y), m.S(2.2f), m.S(2.2f)),
                                   brush.Get(), s * 0.92f);
        }
      }
      break;
    }
    case Glyph::Droplet: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(12.0f, 3.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddBezier(D2D1::BezierSegment(m.P(18.5f, 9.0f), m.P(19.5f, 13.0f), m.P(19.5f, 14.5f)));
      sink->AddArc(D2D1::ArcSegment(m.P(4.5f, 14.5f), D2D1::SizeF(m.S(7.5f), m.S(7.5f)), 0.0f,
                                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
      sink->AddBezier(D2D1::BezierSegment(m.P(4.5f, 13.0f), m.P(5.5f, 9.0f), m.P(12.0f, 3.0f)));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 0.95f);
      break;
    }
    case Glyph::ChevronDown: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(6.5f, 9.8f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(12.0f, 15.6f));
      sink->AddLine(m.P(17.5f, 9.8f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 1.05f);
      break;
    }
    case Glyph::ChevronRight:
    case Glyph::ChevronLeft: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      const bool right = glyph == Glyph::ChevronRight;
      sink->BeginFigure(m.P(right ? 10.0f : 14.0f, 6.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(right ? 16.0f : 8.0f, 12.0f));
      sink->AddLine(m.P(right ? 10.0f : 14.0f, 17.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 1.05f);
      break;
    }
    case Glyph::Plus:
    case Glyph::Minus: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(5.0f, 12.0f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(19.0f, 12.0f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      if (glyph == Glyph::Plus) {
        sink->BeginFigure(m.P(12.0f, 5.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(m.P(12.0f, 19.0f));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
      }
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 1.1f);
      break;
    }
    case Glyph::Check: {
      ComPtr<ID2D1PathGeometry> path = NewPath();
      ComPtr<ID2D1GeometrySink> sink;
      path->Open(&sink);
      sink->BeginFigure(m.P(4.5f, 12.5f), D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(m.P(10.0f, 18.0f));
      sink->AddLine(m.P(19.5f, 6.5f));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      StrokePath(rt, path.Get(), color, s * 1.15f);
      break;
    }
    default:
      break;
  }
}

}  // namespace tt
