#include "render/ui_draw.hpp"
#include <cmath>

namespace overgrid::ui_draw {

namespace {

ComPtr<ID2D1SolidColorBrush> make_brush(ID2D1DeviceContext* dc, const ColorF& c) {
    ComPtr<ID2D1SolidColorBrush> b;
    dc->CreateSolidColorBrush(c.d2d(), &b);
    return b;
}

void line(ID2D1DeviceContext* dc, ID2D1Brush* b, float x1, float y1, float x2, float y2, float w) {
    dc->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), b, w);
}

} // namespace

void fill_rounded_rect(ID2D1DeviceContext* dc, RectF r, float radius, const ColorF& color) {
    if (r.empty() || color.a <= 0.001f) return;
    auto b = make_brush(dc, color);
    if (!b) return;
    if (radius <= 0.1f) {
        dc->FillRectangle(r.d2d(), b.Get());
    } else {
        dc->FillRoundedRectangle(D2D1::RoundedRect(r.d2d(), radius, radius), b.Get());
    }
}

void stroke_rounded_rect(ID2D1DeviceContext* dc, RectF r, float radius, float thickness, const ColorF& color) {
    if (r.empty() || color.a <= 0.001f || thickness <= 0.0f) return;
    auto b = make_brush(dc, color);
    if (!b) return;
    float half = thickness * 0.5f;
    auto rr = r.inset(half, half);
    if (radius <= 0.1f) {
        dc->DrawRectangle(rr.d2d(), b.Get(), thickness);
    } else {
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rr.d2d(), radius, radius), b.Get(), thickness);
    }
}

void fill_circle(ID2D1DeviceContext* dc, PointF center, float radius, const ColorF& color) {
    if (radius <= 0.0f || color.a <= 0.001f) return;
    auto b = make_brush(dc, color);
    if (!b) return;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center.x, center.y), radius, radius), b.Get());
}

void draw_text(ID2D1DeviceContext* dc, GpuContext& gpu, std::string_view utf8, RectF r,
               float size_dip, const ColorF& color, FontStyleKey style,
               DWRITE_TEXT_ALIGNMENT h_align, DWRITE_PARAGRAPH_ALIGNMENT v_align, bool wrap) {
    if (utf8.empty() || r.empty() || color.a <= 0.001f) return;
    auto* fmt = gpu.text_format(size_dip, style, h_align, v_align, wrap);
    if (!fmt) return;
    auto b = make_brush(dc, color);
    if (!b) return;
    auto w = utf8_to_wide(utf8);
    dc->DrawTextW(w.c_str(), static_cast<UINT32>(w.size()), fmt, r.d2d(), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void draw_icon(ID2D1DeviceContext* dc, IconId icon, RectF box, const ColorF& color, float stroke) {
    auto b = make_brush(dc, color);
    if (!b) return;

    float s = std::min(box.w, box.h);
    float ox = box.x + (box.w - s) * 0.5f;
    float oy = box.y + (box.h - s) * 0.5f;
    auto px = [&](float nx) { return ox + nx * s / 24.0f; };
    auto py = [&](float ny) { return oy + ny * s / 24.0f; };
    float sw = std::max(1.2f, stroke * s / 18.0f);

    switch (icon) {
        case IconId::Board: {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(3), py(3), px(10), py(10)), 1.5f, 1.5f), b.Get(), sw);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(14), py(3), px(21), py(10)), 1.5f, 1.5f), b.Get(), sw);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(3), py(14), px(10), py(21)), 1.5f, 1.5f), b.Get(), sw);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(14), py(14), px(21), py(21)), 1.5f, 1.5f), b.Get(), sw);
            break;
        }
        case IconId::Settings:
        case IconId::Gear: {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(12)), s * 3.5f / 24.0f, s * 3.5f / 24.0f), b.Get(), sw);
            for (int i = 0; i < 8; ++i) {
                float a = i * 3.14159265f / 4.0f;
                line(dc, b.Get(),
                     px(12 + std::cos(a) * 6.0f), py(12 + std::sin(a) * 6.0f),
                     px(12 + std::cos(a) * 9.0f), py(12 + std::sin(a) * 9.0f), sw);
            }
            break;
        }
        case IconId::Plugins: {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(4), py(6), px(20), py(20)), 2.5f, 2.5f), b.Get(), sw);
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(5)), s * 2.2f / 24.0f, s * 2.2f / 24.0f), b.Get(), sw);
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(13)), s * 2.0f / 24.0f, s * 2.0f / 24.0f), b.Get(), sw);
            break;
        }
        case IconId::Plus: {
            line(dc, b.Get(), px(12), py(5), px(12), py(19), sw);
            line(dc, b.Get(), px(5), py(12), px(19), py(12), sw);
            break;
        }
        case IconId::Close: {
            line(dc, b.Get(), px(6), py(6), px(18), py(18), sw);
            line(dc, b.Get(), px(18), py(6), px(6), py(18), sw);
            break;
        }
        case IconId::Pin: {
            line(dc, b.Get(), px(12), py(16), px(12), py(21), sw);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(7), py(4), px(17), py(15)), 2.0f, 2.0f), b.Get(), sw);
            break;
        }
        case IconId::PinOff: {
            line(dc, b.Get(), px(4), py(4), px(20), py(20), sw);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(7), py(5), px(17), py(14)), 2.0f, 2.0f), b.Get(), sw);
            break;
        }
        case IconId::Hide: {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(12)), s * 8.0f / 24.0f, s * 4.5f / 24.0f), b.Get(), sw);
            line(dc, b.Get(), px(4), py(4), px(20), py(20), sw);
            break;
        }
        case IconId::Power: {
            line(dc, b.Get(), px(12), py(3), px(12), py(12), sw);
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(13.5f)), s * 6.5f / 24.0f, s * 6.5f / 24.0f), b.Get(), sw);
            break;
        }
        case IconId::Anchor: {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(6)), s * 2.2f / 24.0f, s * 2.2f / 24.0f), b.Get(), sw);
            line(dc, b.Get(), px(12), py(8.5f), px(12), py(20), sw);
            line(dc, b.Get(), px(7), py(12), px(17), py(12), sw);
            line(dc, b.Get(), px(6), py(17), px(12), py(20), sw);
            line(dc, b.Get(), px(18), py(17), px(12), py(20), sw);
            break;
        }
        case IconId::Reset:
        case IconId::Refresh: {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(12)), s * 7.0f / 24.0f, s * 7.0f / 24.0f), b.Get(), sw);
            line(dc, b.Get(), px(16), py(5), px(20), py(5), sw);
            line(dc, b.Get(), px(20), py(5), px(20), py(9), sw);
            break;
        }
        case IconId::Play: {
            line(dc, b.Get(), px(8), py(5), px(19), py(12), sw);
            line(dc, b.Get(), px(19), py(12), px(8), py(19), sw);
            line(dc, b.Get(), px(8), py(19), px(8), py(5), sw);
            break;
        }
        case IconId::Pause: {
            line(dc, b.Get(), px(9), py(5), px(9), py(19), sw * 1.3f);
            line(dc, b.Get(), px(15), py(5), px(15), py(19), sw * 1.3f);
            break;
        }
        case IconId::Prev: {
            line(dc, b.Get(), px(6), py(6), px(6), py(18), sw);
            line(dc, b.Get(), px(18), py(6), px(10), py(12), sw);
            line(dc, b.Get(), px(10), py(12), px(18), py(18), sw);
            break;
        }
        case IconId::Next: {
            line(dc, b.Get(), px(18), py(6), px(18), py(18), sw);
            line(dc, b.Get(), px(6), py(6), px(14), py(12), sw);
            line(dc, b.Get(), px(14), py(12), px(6), py(18), sw);
            break;
        }
        case IconId::VolumeHigh:
        case IconId::VolumeLow:
        case IconId::VolumeMute: {
            line(dc, b.Get(), px(4), py(9), px(8), py(9), sw);
            line(dc, b.Get(), px(8), py(9), px(13), py(5), sw);
            line(dc, b.Get(), px(13), py(5), px(13), py(19), sw);
            line(dc, b.Get(), px(13), py(19), px(8), py(15), sw);
            line(dc, b.Get(), px(8), py(15), px(4), py(15), sw);
            line(dc, b.Get(), px(4), py(15), px(4), py(9), sw);
            if (icon == IconId::VolumeMute) {
                line(dc, b.Get(), px(16), py(9), px(21), py(15), sw);
                line(dc, b.Get(), px(21), py(9), px(16), py(15), sw);
            } else {
                line(dc, b.Get(), px(16.5f), py(9.5f), px(16.5f), py(14.5f), sw);
                if (icon == IconId::VolumeHigh)
                    line(dc, b.Get(), px(19.5f), py(7.5f), px(19.5f), py(16.5f), sw);
            }
            break;
        }
        case IconId::Notes: {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(5), py(3), px(19), py(21)), 2.0f, 2.0f), b.Get(), sw);
            line(dc, b.Get(), px(8), py(8), px(16), py(8), sw);
            line(dc, b.Get(), px(8), py(12), px(16), py(12), sw);
            line(dc, b.Get(), px(8), py(16), px(13), py(16), sw);
            break;
        }
        case IconId::Timer: {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(12), py(13)), s * 7.0f / 24.0f, s * 7.0f / 24.0f), b.Get(), sw);
            line(dc, b.Get(), px(12), py(13), px(12), py(9), sw);
            line(dc, b.Get(), px(12), py(13), px(15), py(13), sw);
            line(dc, b.Get(), px(9), py(3), px(15), py(3), sw);
            break;
        }
        case IconId::Media: {
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(8), py(17)), s * 2.5f / 24.0f, s * 2.5f / 24.0f), b.Get(), sw);
            dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px(17), py(15)), s * 2.5f / 24.0f, s * 2.5f / 24.0f), b.Get(), sw);
            line(dc, b.Get(), px(10.5f), py(17), px(10.5f), py(6), sw);
            line(dc, b.Get(), px(19.5f), py(15), px(19.5f), py(4), sw);
            line(dc, b.Get(), px(10.5f), py(6), px(19.5f), py(4), sw);
            break;
        }
        case IconId::Window:
        case IconId::Monitor: {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(3), py(4), px(21), py(18)), 2.0f, 2.0f), b.Get(), sw);
            line(dc, b.Get(), px(3), py(9), px(21), py(9), sw);
            break;
        }
        case IconId::Check: {
            line(dc, b.Get(), px(5), py(12), px(10), py(17), sw * 1.15f);
            line(dc, b.Get(), px(10), py(17), px(19), py(7), sw * 1.15f);
            break;
        }
        case IconId::ArrowUp: {
            line(dc, b.Get(), px(12), py(18), px(12), py(6), sw);
            line(dc, b.Get(), px(7), py(11), px(12), py(6), sw);
            line(dc, b.Get(), px(17), py(11), px(12), py(6), sw);
            break;
        }
        case IconId::ArrowDown: {
            line(dc, b.Get(), px(12), py(6), px(12), py(18), sw);
            line(dc, b.Get(), px(7), py(13), px(12), py(18), sw);
            line(dc, b.Get(), px(17), py(13), px(12), py(18), sw);
            break;
        }
        default: {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px(5), py(5), px(19), py(19)), 2.0f, 2.0f), b.Get(), sw);
            break;
        }
    }
}

void draw_button(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                 RectF r, std::string_view label, IconId* icon,
                 bool hovered, bool active, bool danger, float radius, float font_size) {
    ColorF bg = theme.control_idle;
    ColorF border = theme.border_subtle;
    ColorF fg = theme.text_primary;

    if (danger) {
        bg = hovered ? theme.danger_hover : theme.danger_base.with_alpha(active ? 0.9f : 0.25f);
        border = theme.danger_base.with_alpha(hovered ? 0.9f : 0.45f);
    } else if (active) {
        bg = hovered ? theme.accent_hover : theme.accent_primary;
        border = theme.border_accent;
    } else if (hovered) {
        bg = theme.control_hover;
        border = theme.border_accent;
    }

    fill_rounded_rect(dc, r, radius, bg);
    stroke_rounded_rect(dc, r, radius, 1.0f, border);

    if (icon && label.empty()) {
        float pad = std::min(r.w, r.h) * 0.22f;
        draw_icon(dc, *icon, r.inset(pad, pad), fg);
    } else if (icon && !label.empty()) {
        float isz = std::min(16.0f, r.h - 10.0f);
        RectF icon_r{ r.x + 10.0f, r.y + (r.h - isz) * 0.5f, isz, isz };
        draw_icon(dc, *icon, icon_r, fg);
        RectF text_r{ icon_r.right() + 6.0f, r.y, std::max(0.0f, r.w - (icon_r.right() - r.x) - 14.0f), r.h };
        draw_text(dc, gpu, label, text_r, font_size, fg, FontStyleKey::SemiBold,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else if (!label.empty()) {
        draw_text(dc, gpu, label, r.inset(8.0f, 0.0f), font_size, fg, FontStyleKey::SemiBold,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}

void draw_checkbox(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                   RectF r, std::string_view label, bool checked, bool hovered) {
    float box_sz = 18.0f;
    RectF box{ r.x, r.y + (r.h - box_sz) * 0.5f, box_sz, box_sz };
    ColorF bg = checked ? theme.accent_primary : (hovered ? theme.control_hover : theme.control_idle);
    ColorF border = (checked || hovered) ? theme.border_accent : theme.border_subtle;
    fill_rounded_rect(dc, box, 5.0f, bg);
    stroke_rounded_rect(dc, box, 5.0f, 1.0f, border);
    if (checked) {
        draw_icon(dc, IconId::Check, box.inset(3.0f, 3.0f), theme.text_primary, 2.0f);
    }
    RectF text_r{ box.right() + 8.0f, r.y, std::max(0.0f, r.w - box_sz - 8.0f), r.h };
    draw_text(dc, gpu, label, text_r, 12.5f, theme.text_primary);
}

void draw_slider(ID2D1DeviceContext* dc, const ThemePalette& theme,
                 RectF r, float value_01, bool hovered, bool disabled) {
    value_01 = std::clamp(value_01, 0.0f, 1.0f);
    float alpha = disabled ? 0.35f : 1.0f;
    float track_h = 4.0f;
    float cy = r.y + r.h * 0.5f;
    float pad = 8.0f;
    float track_w = std::max(4.0f, r.w - pad * 2.0f);
    RectF track{ r.x + pad, cy - track_h * 0.5f, track_w, track_h };
    fill_rounded_rect(dc, track, 2.0f, theme.control_hover.with_alpha(alpha));

    RectF filled{ track.x, track.y, track_w * value_01, track_h };
    fill_rounded_rect(dc, filled, 2.0f, theme.accent_glow.with_alpha(alpha));

    float thumb_r = hovered && !disabled ? 7.5f : 6.0f;
    PointF thumb{ track.x + track_w * value_01, cy };
    fill_circle(dc, thumb, thumb_r, theme.text_primary.with_alpha(alpha));
}

void draw_edge_fused_shell(ID2D1DeviceContext* dc, GpuContext& gpu,
                           RectF body, int edge_index, float outer_radius, float ear_radius,
                           const ColorF& fill_color, const ColorF& border_color) {
    if (body.empty() || fill_color.a <= 0.001f || !gpu.d2d_factory()) return;

    float r = std::min(outer_radius, std::min(body.w, body.h) * 0.45f);
    float e = std::min(ear_radius, std::min(body.w, body.h) * 0.45f);

    ComPtr<ID2D1PathGeometry> fill_geo;
    ComPtr<ID2D1PathGeometry> stroke_geo;
    if (FAILED(gpu.d2d_factory()->CreatePathGeometry(&fill_geo))) return;
    if (FAILED(gpu.d2d_factory()->CreatePathGeometry(&stroke_geo))) return;

    ComPtr<ID2D1GeometrySink> fsink, ssink;
    if (FAILED(fill_geo->Open(&fsink)) || FAILED(stroke_geo->Open(&ssink))) return;

    auto add_arc = [](ID2D1GeometrySink* sink, float x, float y, float rad, D2D1_SWEEP_DIRECTION dir) {
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(x, y),
            D2D1::SizeF(rad, rad),
            0.0f,
            dir,
            D2D1_ARC_SIZE_SMALL));
    };

    float L = body.x, T = body.y, R = body.right(), B = body.bottom();

    // Build BOTH the closed fill shape (flush to the screen edge) AND the open border curve
    // (only along the inner exposed contour, NEVER drawing a seam line on the screen edge!)
    auto emit_contour = [&](ID2D1GeometrySink* sink, bool closed) {
        switch (edge_index) {
            case 0: { // Top edge: flush at T, concave ears curve outward at (L - e, T) and (R + e, T)
                sink->BeginFigure(D2D1::Point2F(L - e, T), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, L, T + e, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L, B - r));
                add_arc(sink, L + r, B, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - r, B));
                add_arc(sink, R, B - r, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R, T + e));
                add_arc(sink, R + e, T, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
            case 1: { // Bottom edge: flush at B, concave ears curve outward at (L - e, B) and (R + e, B)
                sink->BeginFigure(D2D1::Point2F(L - e, B), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, L, B - e, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L, T + r));
                add_arc(sink, L + r, T, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - r, T));
                add_arc(sink, R, T + r, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R, B - e));
                add_arc(sink, R + e, B, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
            case 2: { // Left edge: flush at L, concave ears curve outward at (L, T - e) and (L, B + e)
                sink->BeginFigure(D2D1::Point2F(L, T - e), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, L + e, T, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - r, T));
                add_arc(sink, R, T + r, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R, B - r));
                add_arc(sink, R - r, B, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L + e, B));
                add_arc(sink, L, B + e, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
            case 3: { // Right edge: flush at R, concave ears curve outward at (R, T - e) and (R, B + e)
                sink->BeginFigure(D2D1::Point2F(R, T - e), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, R - e, T, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L + r, T));
                add_arc(sink, L, T + r, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L, B - r));
                add_arc(sink, L + r, B, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - e, B));
                add_arc(sink, R, B + e, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
        }
    };

    emit_contour(fsink.Get(), true);
    emit_contour(ssink.Get(), false);
    fsink->Close();
    ssink->Close();

    if (auto fb = make_brush(dc, fill_color)) {
        dc->FillGeometry(fill_geo.Get(), fb.Get());
    }
    if (border_color.a > 0.001f) {
        if (auto sb = make_brush(dc, border_color)) {
            dc->DrawGeometry(stroke_geo.Get(), sb.Get(), 1.15f);
        }
    }
}

} // namespace overgrid::ui_draw
