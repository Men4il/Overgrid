#include "ui/tile_chrome_window.hpp"
#include "render/ui_draw.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace overgrid {

TileChromeWindow::TileChromeWindow(GpuContext& gpu, const ThemePalette& theme, Callbacks cb)
    : DCompWindow(gpu), theme_(theme), cb_(std::move(cb)) {}

bool TileChromeWindow::create(HINSTANCE hinst) {
    bool ok = create_window(
        hinst,
        L"OvergridNativeTileChrome",
        L"Overgrid Tile Chrome",
        WS_POPUP,
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        0, 0, 1920, 1080);
    if (ok) {
        set_lock_external_zorder(true);
        update_hit_region();
    }
    return ok;
}

void TileChromeWindow::position_on_monitor(const MonitorInfo& mon) {
    monitor_ = mon;
    set_bounds(mon.bounds.left, mon.bounds.top,
               mon.bounds.right - mon.bounds.left,
               mon.bounds.bottom - mon.bounds.top,
               mon.dpi_scale, nullptr);
    update_hit_region();
}

void TileChromeWindow::update_hit_region() {
    if (!hwnd_) return;
    if (is_resizing_) {
        if (region_is_empty_for_drag_) {
            set_click_through(false);
            region_is_empty_for_drag_ = false;
        }
        if (!region_is_full_) {
            SetWindowRgn(hwnd_, nullptr, FALSE);
            region_is_full_ = true;
        }
        return;
    }

    bool any_drag = false;
    for (const auto& item : items_) {
        if (item.is_drag_highlighted) { any_drag = true; break; }
    }
    if (any_drag) {
        // Keep full window unclipped so drag border & ghost contour render anywhere on screen,
        // while WS_EX_TRANSPARENT keeps it 100% click-through with zero HRGN rebuilds per frame!
        if (!region_is_empty_for_drag_) {
            set_click_through(true);
            region_is_empty_for_drag_ = true;
        }
        if (!region_is_full_) {
            SetWindowRgn(hwnd_, nullptr, FALSE);
            region_is_full_ = true;
        }
        return;
    }

    if (region_is_empty_for_drag_) {
        set_click_through(false);
        region_is_empty_for_drag_ = false;
    }
    region_is_full_ = false;
    HRGN total = CreateRectRgn(0, 0, 0, 0);
    if (!total) return;

    auto add_rect = [&](float x, float y, float w, float h) {
        if (w <= 0.0f || h <= 0.0f) return;
        int l = static_cast<int>(std::floor(x * dpi_scale_));
        int t = static_cast<int>(std::floor(y * dpi_scale_));
        int r = static_cast<int>(std::ceil((x + w) * dpi_scale_));
        int b = static_cast<int>(std::ceil((y + h) * dpi_scale_));
        if (r <= l || b <= t) return;
        HRGN piece = CreateRectRgn(l, t, r, b);
        if (piece) {
            CombineRgn(total, total, piece, RGN_OR);
            DeleteObject(piece);
        }
    };

    for (const auto& item : items_) {
        const RectF& r = item.rect_dip;
        if (r.w < 50.0f || r.h < 40.0f) continue;

        // Cut out the interior completely so cross-process apps inside every cell receive 100% of mouse input!
        // Only the thin perimeter resize strips (and the top-right pill when Alt is held) belong to TileChromeWindow.
        float ox = r.x - 3.0f;
        float oy = r.y - 3.0f;
        float ow = r.w + 6.0f;
        float oh = r.h + 6.0f;
        float et = kEdgeThickness;

        add_rect(ox, oy, et, oh);                 // Left edge
        add_rect(ox + ow - et, oy, et, oh);       // Right edge
        add_rect(ox, oy, ow, et);                 // Top edge
        add_rect(ox, oy + oh - et, ow, et);       // Bottom edge

        if (is_pill_visible_for(item.tile_id)) {
            RectF pill = pill_rect_for(r);
            add_rect(pill.x - 1.0f, pill.y - 1.0f, pill.w + 2.0f, pill.h + 2.0f);
        }
    }

    if (SetWindowRgn(hwnd_, total, FALSE) == 0) {
        DeleteObject(total);
    }
}

void TileChromeWindow::set_items(std::vector<TileChromeItem> items) {
    std::stable_sort(items.begin(), items.end(), [](const TileChromeItem& a, const TileChromeItem& b) {
        return a.z_index < b.z_index;
    });
    items_ = std::move(items);
    if (!is_resizing_) {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            float dx = static_cast<float>(cur.x - monitor_.bounds.left) / dpi_scale_;
            float dy = static_cast<float>(cur.y - monitor_.bounds.top) / dpi_scale_;
            hovered_tile_id_ = tile_at_dip(dx, dy);
            hover_ = hit_test_dip(dx, dy);
        } else {
            hovered_tile_id_.clear();
        }
    }
    update_hit_region();
    animating_ = true;
    invalidate();
}

void TileChromeWindow::set_alt_held(bool alt_held) {
    if (alt_held_ == alt_held) return;
    alt_held_ = alt_held;
    if (!is_resizing_) {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            float dx = static_cast<float>(cur.x - monitor_.bounds.left) / dpi_scale_;
            float dy = static_cast<float>(cur.y - monitor_.bounds.top) / dpi_scale_;
            hovered_tile_id_ = tile_at_dip(dx, dy);
            hover_ = hit_test_dip(dx, dy);
        } else {
            hovered_tile_id_.clear();
            if (!is_pill_visible_for(hover_.tile_id) &&
                (hover_.kind == HitKind::GearBtn || hover_.kind == HitKind::CloseBtn)) {
                hover_ = {};
            }
        }
    }
    if (!alt_held_ && controls_mode_ != TileControlsDisplayMode::Always) {
        for (auto& [_, st] : anim_states_) st.pill_alpha = 0.0f;
    }
    update_hit_region();
    animating_ = true;
    invalidate();
    if (hwnd_ && !wake_posted_) {
        wake_posted_ = true;
        PostMessageW(hwnd_, kMsgSyncHover, 0, 0);
    }
}

void TileChromeWindow::set_controls_mode(TileControlsDisplayMode mode) {
    if (controls_mode_ == mode) return;
    controls_mode_ = mode;
    if (!is_resizing_) {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            float dx = static_cast<float>(cur.x - monitor_.bounds.left) / dpi_scale_;
            float dy = static_cast<float>(cur.y - monitor_.bounds.top) / dpi_scale_;
            hovered_tile_id_ = tile_at_dip(dx, dy);
            hover_ = hit_test_dip(dx, dy);
        } else {
            hovered_tile_id_.clear();
            if (!is_pill_visible_for(hover_.tile_id) &&
                (hover_.kind == HitKind::GearBtn || hover_.kind == HitKind::CloseBtn)) {
                hover_ = {};
            }
        }
    }
    for (const auto& item : items_) {
        if (!is_pill_visible_for(item.tile_id)) {
            anim_states_[item.tile_id].pill_alpha = 0.0f;
        }
    }
    update_hit_region();
    animating_ = true;
    invalidate();
    if (hwnd_ && !wake_posted_) {
        wake_posted_ = true;
        PostMessageW(hwnd_, kMsgSyncHover, 0, 0);
    }
}

void TileChromeWindow::on_global_mouse_move(int sx, int sy) {
    if (!is_visible() || is_resizing_) return;
    update_hover_from_screen_point(sx, sy, true);
}

void TileChromeWindow::update_hover_from_screen_point(int sx, int sy, bool post_wake) {
    float dx = static_cast<float>(sx - monitor_.bounds.left) / dpi_scale_;
    float dy = static_cast<float>(sy - monitor_.bounds.top) / dpi_scale_;
    std::string next_hovered_tile = tile_at_dip(dx, dy);
    bool hovered_tile_changed = (next_hovered_tile != hovered_tile_id_);
    if (hovered_tile_changed) {
        hovered_tile_id_ = std::move(next_hovered_tile);
        if (controls_mode_ == TileControlsDisplayMode::AltHovered && alt_held_) {
            update_hit_region();
        }
    }
    auto next = hit_test_dip(dx, dy);
    bool hit_changed = !next.same_target(hover_);
    if (hit_changed) {
        hover_ = std::move(next);
    }
    bool needs_redraw = hit_changed ||
                        (hovered_tile_changed && controls_mode_ == TileControlsDisplayMode::AltHovered && alt_held_);
    if (needs_redraw) {
        animating_ = true;
        invalidate();
        if (post_wake && hwnd_ && !wake_posted_) {
            wake_posted_ = true;
            PostMessageW(hwnd_, kMsgSyncHover, 0, 0);
        }
    }
}

bool TileChromeWindow::tick(double now_sec) {
    if (!animating_) return false;
    double dt = last_tick_sec_ > 0.0 ? std::clamp(now_sec - last_tick_sec_, 0.001, 0.05) : 0.016;
    last_tick_sec_ = now_sec;
    float k = 1.0f - std::exp(static_cast<float>(-18.0 * dt));

    // Keep hover state strictly synchronized with live cursor position so edge strips never stick
    if (!is_resizing_) {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            float dx = static_cast<float>(cur.x - monitor_.bounds.left) / dpi_scale_;
            float dy = static_cast<float>(cur.y - monitor_.bounds.top) / dpi_scale_;
            std::string live_tile = tile_at_dip(dx, dy);
            if (live_tile != hovered_tile_id_) {
                hovered_tile_id_ = std::move(live_tile);
                if (controls_mode_ == TileControlsDisplayMode::AltHovered && alt_held_) {
                    update_hit_region();
                }
            }
            auto live = hit_test_dip(dx, dy);
            if (!live.same_target(hover_)) {
                hover_ = std::move(live);
            }
        }
    }

    bool still = false;
    for (const auto& item : items_) {
        auto& st = anim_states_[item.tile_id];
        bool pill_vis = is_pill_visible_for(item.tile_id);
        bool pill_hot = pill_vis && (hover_.tile_id == item.tile_id &&
                                     (hover_.kind == HitKind::GearBtn || hover_.kind == HitKind::CloseBtn));
        bool edge_hot = (is_resizing_ && resize_tile_id_ == item.tile_id) ||
                        (!is_resizing_ && hover_.kind == HitKind::ResizeEdge && hover_.tile_id == item.tile_id);
        if (edge_hot) st.last_edges = is_resizing_ ? resize_edges_ : hover_.edges;

        float t_pill = pill_vis ? (pill_hot ? 0.98f : 0.78f) : 0.0f;
        float t_edge = edge_hot ? 0.90f : 0.0f;
        float t_drag = item.is_drag_highlighted ? 1.0f : 0.0f;

        st.pill_alpha = lerp(st.pill_alpha, t_pill, k);
        st.edge_alpha = lerp(st.edge_alpha, t_edge, k);
        // Snap drag highlight immediately when active so drag visual has 0ms lag behind cursor
        st.drag_alpha = item.is_drag_highlighted ? 1.0f : lerp(st.drag_alpha, t_drag, k);

        if (std::fabs(st.pill_alpha - t_pill) > 0.005f ||
            std::fabs(st.edge_alpha - t_edge) > 0.005f ||
            std::fabs(st.drag_alpha - t_drag) > 0.005f) {
            still = true;
        } else {
            st.pill_alpha = t_pill;
            st.edge_alpha = t_edge;
            st.drag_alpha = t_drag;
        }
    }

    animating_ = still;
    invalidate();
    return still;
}

RectF TileChromeWindow::pill_rect_for(const RectF& tile_r) const {
    float pw = 74.0f;
    float ph = 36.0f;
    return { tile_r.right() - pw - 10.0f, tile_r.y + 8.0f, pw, ph };
}

RectF TileChromeWindow::gear_rect_for(const RectF& pill) const {
    return { pill.x + 4.0f, pill.y + 3.0f, 32.0f, 30.0f };
}

RectF TileChromeWindow::close_rect_for(const RectF& pill) const {
    return { pill.x + 38.0f, pill.y + 3.0f, 32.0f, 30.0f };
}

bool TileChromeWindow::is_pill_visible_for(const std::string& tile_id) const {
    switch (controls_mode_) {
        case TileControlsDisplayMode::Always:
            return true;
        case TileControlsDisplayMode::AltAll:
            return alt_held_;
        case TileControlsDisplayMode::AltHovered:
        default:
            return alt_held_ && !hovered_tile_id_.empty() && hovered_tile_id_ == tile_id;
    }
}

std::string TileChromeWindow::tile_at_dip(float x, float y) const {
    // Hit-test from front-most (highest z_index) to back-most
    for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
        const auto& item = *it;
        if (item.rect_dip.w < 50.0f || item.rect_dip.h < 40.0f) continue;
        RectF outer{ item.rect_dip.x - 3.0f, item.rect_dip.y - 3.0f,
                     item.rect_dip.w + 6.0f, item.rect_dip.h + 6.0f };
        if (outer.contains(x, y) || pill_rect_for(item.rect_dip).contains(x, y)) {
            return item.tile_id;
        }
    }
    return {};
}

TileChromeWindow::HitResult TileChromeWindow::hit_test_dip(float x, float y) const {
    // Hit-test from front-most (highest z_index) to back-most
    for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
        const auto& item = *it;
        if (item.rect_dip.w < 50.0f || item.rect_dip.h < 40.0f) continue;

        RectF pill = pill_rect_for(item.rect_dip);
        if (is_pill_visible_for(item.tile_id) && pill.contains(x, y)) {
            RectF g = gear_rect_for(pill);
            if (g.contains(x, y)) return { HitKind::GearBtn, item.tile_id, EDGE_NONE, pill, g };
            RectF c = close_rect_for(pill);
            if (c.contains(x, y)) return { HitKind::CloseBtn, item.tile_id, EDGE_NONE, pill, c };
            return { HitKind::GearBtn, item.tile_id, EDGE_NONE, pill, g };
        }

        // Expand slightly outside card for comfortable edge grabbing
        RectF outer{ item.rect_dip.x - 3.0f, item.rect_dip.y - 3.0f,
                     item.rect_dip.w + 6.0f, item.rect_dip.h + 6.0f };
        if (!outer.contains(x, y)) continue;

        uint32_t edges = EDGE_NONE;
        if (x - outer.x <= kEdgeThickness) edges |= EDGE_LEFT;
        else if (outer.right() - x <= kEdgeThickness) edges |= EDGE_RIGHT;
        if (y - outer.y <= kEdgeThickness) edges |= EDGE_TOP;
        else if (outer.bottom() - y <= kEdgeThickness) edges |= EDGE_BOTTOM;

        // Corner widening
        if (edges != EDGE_NONE) {
            if (x - outer.x <= kCornerSize && (edges & (EDGE_TOP | EDGE_BOTTOM))) edges |= EDGE_LEFT;
            if (outer.right() - x <= kCornerSize && (edges & (EDGE_TOP | EDGE_BOTTOM))) edges |= EDGE_RIGHT;
            if (y - outer.y <= kCornerSize && (edges & (EDGE_LEFT | EDGE_RIGHT))) edges |= EDGE_TOP;
            if (outer.bottom() - y <= kCornerSize && (edges & (EDGE_LEFT | EDGE_RIGHT))) edges |= EDGE_BOTTOM;
            return { HitKind::ResizeEdge, item.tile_id, edges, pill, {} };
        }
    }
    return {};
}

HCURSOR TileChromeWindow::cursor_for_hit(const HitResult& hit) const {
    if (hit.kind == HitKind::GearBtn || hit.kind == HitKind::CloseBtn) {
        return LoadCursorW(nullptr, IDC_HAND);
    }
    if (hit.kind == HitKind::ResizeEdge) {
        bool l = (hit.edges & EDGE_LEFT) != 0;
        bool r = (hit.edges & EDGE_RIGHT) != 0;
        bool t = (hit.edges & EDGE_TOP) != 0;
        bool b = (hit.edges & EDGE_BOTTOM) != 0;
        if ((l && t) || (r && b)) return LoadCursorW(nullptr, IDC_SIZENWSE);
        if ((r && t) || (l && b)) return LoadCursorW(nullptr, IDC_SIZENESW);
        if (l || r) return LoadCursorW(nullptr, IDC_SIZEWE);
        if (t || b) return LoadCursorW(nullptr, IDC_SIZENS);
    }
    return LoadCursorW(nullptr, IDC_ARROW);
}

void TileChromeWindow::on_render(ID2D1DeviceContext* dc, float, float) {
    for (const auto& item : items_) {
        const RectF& r = item.rect_dip;
        if (r.w < 60.0f || r.h < 45.0f) continue;

        auto& st = anim_states_[item.tile_id];

        // Space+Drag visual:
        // - Live mode (drag_preview_ghost == false): clean accent glow border only (no ghost overlay)
        // - Ghost mode (drag_preview_ghost == true): translucent target ghost card + title & dimensions
        float drag_a = item.is_drag_highlighted ? 1.0f : st.drag_alpha;
        if (drag_a > 0.01f) {
            if (item.drag_preview_ghost) {
                ui_draw::fill_rounded_rect(dc, r, 12.0f, theme_.accent_soft.with_alpha(0.32f * drag_a));
                std::string ghost_lbl = item.title.empty() ? "Перенос ячейки" : item.title;
                std::string dims = std::to_string(static_cast<int>(std::lround(r.w))) + " × " +
                                   std::to_string(static_cast<int>(std::lround(r.h)));
                ui_draw::draw_text(dc, gpu_, ghost_lbl + "\n" + dims, r.inset(16.0f, 16.0f), 13.5f,
                                   theme_.text_primary.with_alpha(0.95f * drag_a), FontStyleKey::SemiBold,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            }
            ui_draw::stroke_rounded_rect(dc, r, 12.0f, 2.2f, theme_.accent_glow.with_alpha(0.92f * drag_a));

            if (item.drag_preview_ghost && item.is_drag_highlighted) {
                std::string badge_txt = "✥ " + (item.title.empty() ? std::string("Ячейка") : item.title);
                float max_bw = std::max(80.0f, std::min(r.w - 20.0f, 280.0f));
                float bw = std::clamp<float>(static_cast<float>(badge_txt.size()) * 6.8f + 26.0f, 96.0f, max_bw);
                RectF badge_r{ r.x + (r.w - bw) * 0.5f, r.y + 8.0f, bw, 26.0f };
                ui_draw::fill_rounded_rect(dc, badge_r, 9.0f, theme_.surface_base.with_alpha(0.92f * drag_a));
                ui_draw::stroke_rounded_rect(dc, badge_r, 9.0f, 1.2f, theme_.accent_glow.with_alpha(0.85f * drag_a));
                ui_draw::draw_text(dc, gpu_, badge_txt, badge_r.inset(8.0f, 0.0f), 11.5f,
                                   theme_.text_primary.with_alpha(drag_a), FontStyleKey::SemiBold,
                                   DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }

        // Hover/active resize edge glow (smoothly animated!)
        if (st.edge_alpha > 0.01f) {
            uint32_t e = st.last_edges;
            ColorF glow = theme_.accent_glow.with_alpha(st.edge_alpha);
            if (e & EDGE_LEFT)   ui_draw::fill_rounded_rect(dc, { r.x, r.y + 6.0f, 3.0f, r.h - 12.0f }, 1.5f, glow);
            if (e & EDGE_RIGHT)  ui_draw::fill_rounded_rect(dc, { r.right() - 3.0f, r.y + 6.0f, 3.0f, r.h - 12.0f }, 1.5f, glow);
            if (e & EDGE_TOP)    ui_draw::fill_rounded_rect(dc, { r.x + 6.0f, r.y, r.w - 12.0f, 3.0f }, 1.5f, glow);
            if (e & EDGE_BOTTOM) ui_draw::fill_rounded_rect(dc, { r.x + 6.0f, r.bottom() - 3.0f, r.w - 12.0f, 3.0f }, 1.5f, glow);
        }

        // Gear & Close floating capsule in top-right corner
        if (st.pill_alpha > 0.01f) {
            RectF pill = pill_rect_for(r);
            float alpha = st.pill_alpha;
            float icon_alpha = std::clamp(alpha * 1.15f, 0.0f, 1.0f);

            ui_draw::fill_rounded_rect(dc, pill, 11.0f, theme_.surface_base.with_alpha(alpha));
            ui_draw::stroke_rounded_rect(dc, pill, 11.0f, 1.0f, theme_.border_subtle.with_alpha(alpha));

            RectF g = gear_rect_for(pill);
            RectF c = close_rect_for(pill);

            bool pill_vis = is_pill_visible_for(item.tile_id);
            if (pill_vis && hover_.tile_id == item.tile_id && hover_.kind == HitKind::GearBtn) {
                ui_draw::fill_rounded_rect(dc, g, 8.0f, theme_.control_hover.with_alpha(theme_.control_hover.a * alpha));
            }
            if (pill_vis && hover_.tile_id == item.tile_id && hover_.kind == HitKind::CloseBtn) {
                ui_draw::fill_rounded_rect(dc, c, 8.0f, theme_.danger_base.with_alpha(theme_.danger_base.a * alpha));
            }

            ui_draw::draw_icon(dc, ui_draw::IconId::Gear, g.inset(8.0f, 7.0f), theme_.text_primary.with_alpha(icon_alpha));
            ui_draw::draw_icon(dc, ui_draw::IconId::Close, c.inset(9.0f, 8.0f), theme_.text_primary.with_alpha(icon_alpha));
        }
    }
}

LRESULT TileChromeWindow::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case kMsgSyncHover: {
            handled = true;
            wake_posted_ = false;
            return 0;
        }
        case WM_NCHITTEST: {
            handled = true;
            if (is_resizing_) return HTCLIENT;
            POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            float dx = static_cast<float>(pt.x - monitor_.bounds.left) / dpi_scale_;
            float dy = static_cast<float>(pt.y - monitor_.bounds.top) / dpi_scale_;
            auto hit = hit_test_dip(dx, dy);
            if (!hit.same_target(hover_)) {
                hover_ = hit;
                animating_ = true;
                invalidate();
            }
            return hit.kind != HitKind::None ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lparam) == HTCLIENT) {
                handled = true;
                POINT pt{};
                GetCursorPos(&pt);
                float dx = static_cast<float>(pt.x - monitor_.bounds.left) / dpi_scale_;
                float dy = static_cast<float>(pt.y - monitor_.bounds.top) / dpi_scale_;
                auto hit = is_resizing_ ? HitResult{ HitKind::ResizeEdge, resize_tile_id_, resize_edges_, {}, {} } : hit_test_dip(dx, dy);
                SetCursor(cursor_for_hit(hit));
                return TRUE;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            handled = true;
            if (!tracking_mouse_) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd_, 0 };
                TrackMouseEvent(&tme);
                tracking_mouse_ = true;
            }
            if (is_resizing_) {
                POINT cur{};
                GetCursorPos(&cur);
                if (cb_.on_resize_delta) {
                    cb_.on_resize_delta(resize_tile_id_, resize_edges_, cur.x - resize_start_cursor_.x, cur.y - resize_start_cursor_.y);
                }
                return 0;
            }
            float dx = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float dy = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            auto next = hit_test_dip(dx, dy);
            if (!next.same_target(hover_)) {
                hover_ = next;
                animating_ = true;
                invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            handled = true;
            tracking_mouse_ = false;
            if (!is_resizing_ && hover_.kind != HitKind::None) {
                hover_ = {};
                animating_ = true;
                invalidate();
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            handled = true;
            float dx = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float dy = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            auto hit = hit_test_dip(dx, dy);
            if (hit.kind == HitKind::GearBtn) {
                POINT anchor{
                    monitor_.bounds.left + static_cast<int>(std::lround(hit.btn_rect.right() * dpi_scale_)),
                    monitor_.bounds.top + static_cast<int>(std::lround(hit.btn_rect.bottom() * dpi_scale_))
                };
                if (cb_.on_gear_click) cb_.on_gear_click(hit.tile_id, anchor);
            } else if (hit.kind == HitKind::CloseBtn) {
                if (cb_.on_close_click) cb_.on_close_click(hit.tile_id);
            } else if (hit.kind == HitKind::ResizeEdge) {
                is_resizing_ = true;
                resize_tile_id_ = hit.tile_id;
                resize_edges_ = hit.edges;
                GetCursorPos(&resize_start_cursor_);
                update_hit_region();
                SetCapture(hwnd_);
                if (cb_.on_resize_start) cb_.on_resize_start(resize_tile_id_, resize_edges_);
                invalidate();
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            if (is_resizing_) {
                handled = true;
                is_resizing_ = false;
                resize_tile_id_.clear();
                resize_edges_ = EDGE_NONE;
                if (GetCapture() == hwnd_) ReleaseCapture();
                update_hit_region();
                if (cb_.on_resize_end) cb_.on_resize_end();
                invalidate();
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
