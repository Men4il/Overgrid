#include "ui/overlay_window.hpp"
#include "core/crash_guard.hpp"
#include "core/uri_protocol.hpp"
#include "render/ui_draw.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace overgrid {

OverlayWindow::OverlayWindow(GpuContext& gpu, OverlayConfig& cfg, ThemePalette& theme,
                             PluginManager& plugins, BuiltinWidgets& widgets, Callbacks cb)
    : DCompWindow(gpu), cfg_(cfg), theme_(theme), plugins_(plugins), widgets_(widgets), cb_(std::move(cb)) {}

OverlayWindow::~OverlayWindow() = default;

bool OverlayWindow::create(HINSTANCE hinst) {
    hinst_ = hinst;
    bool ok = create_window(
        hinst,
        L"OvergridNativeOverlay",
        L"GridOverlay",
        WS_POPUP | WS_CLIPCHILDREN,
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        0, 0, 1920, 1080);
    if (ok) {
        // Prevent the board backdrop from ever rising above DockBar, tiles, or popups
        // via click, activation, or stray SetWindowPos calls; only host Z-order sync moves it.
        set_lock_external_zorder(true);
    }
    return ok;
}

void OverlayWindow::on_global_mouse_move(int sx, int sy) {
    if (!is_open_ || !hwnd_ || drag_v_splitter_ >= 0 || drag_h_splitter_ >= 0) return;
    if (mouse_dip_.x < -500.0f) return;
    HWND under = WindowFromPoint(POINT{ sx, sy });
    if (under != hwnd_) {
        mouse_dip_ = { -1000.0f, -1000.0f };
        if (last_hover_sig_ != 0) {
            last_hover_sig_ = 0;
            invalidate();
        }
        if (!hover_clear_posted_) {
            hover_clear_posted_ = true;
            PostMessageW(hwnd_, kMsgClearHover, 0, 0);
        }
    }
}

uint64_t OverlayWindow::compute_hover_sig(PointF pt) const {
    if (!is_open_ || pt.x < -500.0f) return 0;
    const auto& board = cfg_.active_board();
    if (board.is_board_mode) return 0;

    RectF ws = workspace_rect_dip();
    auto geom = grid_layout::compute_grid_geometry(board, ws);

    for (int c = 0; c < board.grid_columns - 1; ++c) {
        if (geom.v_splitter_rect(c, ws.y, ws.h).contains(pt.x, pt.y)) {
            return (1ULL << 32) | static_cast<uint64_t>(c);
        }
    }
    for (int r = 0; r < board.grid_rows - 1; ++r) {
        if (geom.h_splitter_rect(r, ws.x, ws.w).contains(pt.x, pt.y)) {
            return (2ULL << 32) | static_cast<uint64_t>(r);
        }
    }
    float bsz = (board.grid_columns >= 8 || board.grid_rows >= 6) ? 36.0f : 46.0f;
    for (int r = 0; r < board.grid_rows; ++r) {
        for (int c = 0; c < board.grid_columns; ++c) {
            if (grid_layout::is_cell_occupied(board.tiles, r, c)) continue;
            RectF cr = geom.cell_rect(r, c);
            if (cr.contains(pt.x, pt.y)) {
                RectF plus_r{ cr.x + (cr.w - bsz) * 0.5f, cr.y + (cr.h - bsz) * 0.5f, bsz, bsz };
                uint64_t in_plus = plus_r.contains(pt.x, pt.y) ? 1ULL : 0ULL;
                return (3ULL << 32) | (static_cast<uint64_t>(r) << 16) | (static_cast<uint64_t>(c) << 2) | in_plus;
            }
        }
    }
    return 0;
}

void OverlayWindow::position_on_monitor(const MonitorInfo& mon) {
    monitor_ = mon;
    set_bounds(mon.bounds.left, mon.bounds.top,
               mon.bounds.right - mon.bounds.left,
               mon.bounds.bottom - mon.bounds.top,
               mon.dpi_scale, nullptr);
    sync_notes_editors();
}

void OverlayWindow::set_overlay_open(bool open, bool immediate) {
    is_open_ = open;
    set_click_through(!open);
    if (!open) {
        mouse_dip_ = { -1000.0f, -1000.0f };
        tracking_mouse_ = false;
    }

    if (immediate) {
        open_anim_.snap(open ? 1.0f : 0.0f);
    } else {
        open_anim_.animate_to(open ? 1.0f : 0.0f, open ? 22.0f : 26.0f, now_seconds());
    }

    if (open) {
        show(false);
    } else if (immediate || !open_anim_.active) {
        // Widgets are hosted in dedicated WidgetTileWindow instances; OverlayWindow can always hide when closed
        hide();
    } else {
        show(false);
    }

    invalidate();
}

bool OverlayWindow::tick_animation(double now_sec) {
    bool active = false;
    double dt = last_tick_sec_ > 0.0 ? std::clamp(now_sec - last_tick_sec_, 0.001, 0.05) : 0.016;
    last_tick_sec_ = now_sec;

    if (open_anim_.active) {
        bool still = open_anim_.tick(now_sec);
        if (still) {
            active = true;
        } else if (!is_open_) {
            hide();
        }
        invalidate();
    }

    if (edge_ind_anim_) {
        float target = show_edge_indicator_ ? 1.0f : 0.0f;
        float k = 1.0f - std::exp(static_cast<float>(-14.0 * dt));
        edge_ind_alpha_ = lerp(edge_ind_alpha_, target, k);
        if (std::fabs(edge_ind_alpha_ - target) < 0.005f) {
            edge_ind_alpha_ = target;
            edge_ind_anim_ = false;
        } else {
            active = true;
        }
        invalidate();
    }

    return active;
}

RectF OverlayWindow::workspace_rect_dip() const {
    return { 12.0f, 12.0f, std::max(100.0f, dip_width() - 24.0f), std::max(100.0f, dip_height() - 24.0f) };
}

GridGeometry OverlayWindow::current_grid_geometry() const {
    return grid_layout::compute_grid_geometry(cfg_.active_board(), workspace_rect_dip());
}

RectF OverlayWindow::compute_tile_rect_dip(const TileItem& tile) const {
    auto ws = workspace_rect_dip();
    auto geom = grid_layout::compute_grid_geometry(cfg_.active_board(), ws);
    return grid_layout::compute_tile_rect(cfg_.active_board(), geom, tile, ws);
}

RECT OverlayWindow::tile_rect_screen_px(const TileItem& tile) const {
    RectF r = compute_tile_rect_dip(tile);
    // Inset 1px for crisp hairline border around docked window
    RectF inner = r.inset(1.0f, 1.0f);
    return {
        monitor_.bounds.left + static_cast<int>(std::lround(inner.x * dpi_scale_)),
        monitor_.bounds.top + static_cast<int>(std::lround(inner.y * dpi_scale_)),
        monitor_.bounds.left + static_cast<int>(std::lround(inner.right() * dpi_scale_)),
        monitor_.bounds.top + static_cast<int>(std::lround(inner.bottom() * dpi_scale_))
    };
}

void OverlayWindow::sync_notes_editors() {
    // Notes editors are hosted inside their dedicated Z-ordered WidgetTileWindow instances.
}

void OverlayWindow::on_render(ID2D1DeviceContext* dc, float W, float H) {
    const auto& board = cfg_.active_board();
    float open_alpha = open_anim_.value;

    // 1. Backdrop + Cached GPU Dot Pattern + 5px Caelestia Outer Rim (Open Mode / Transition)
    if (open_alpha > 0.01f) {
        ui_draw::fill_rounded_rect(dc, { 0, 0, W, H }, 0.0f, theme_.backdrop.with_alpha(theme_.backdrop.a * open_alpha));

        if (cfg_.show_backdrop_dots) {
            if (auto* dot_brush = gpu_.dot_pattern_brush(dc, theme_)) {
                dot_brush->SetOpacity(open_alpha);
                dc->FillRectangle(D2D1::RectF(0, 0, W, H), dot_brush);
            }
        }

        ui_draw::stroke_rounded_rect(dc, { 0, 0, W, H }, 0.0f, 5.0f, theme_.surface_base.with_alpha(open_alpha));

        // Subtle edge indicator pill when DockBar is auto-hidden (smoothly animated!)
        if (edge_ind_alpha_ > 0.01f && cfg_.dock_bar_auto_hide) {
            RectF ind{};
            switch (cfg_.dock_bar_edge) {
                case DockEdge::Top:    ind = { (W - 140.0f) * 0.5f, 2.0f, 140.0f, 3.0f }; break;
                case DockEdge::Bottom: ind = { (W - 140.0f) * 0.5f, H - 5.0f, 140.0f, 3.0f }; break;
                case DockEdge::Left:   ind = { 2.0f, (H - 140.0f) * 0.5f, 3.0f, 140.0f }; break;
                case DockEdge::Right:  ind = { W - 5.0f, (H - 140.0f) * 0.5f, 3.0f, 140.0f }; break;
            }
            ui_draw::fill_rounded_rect(dc, ind, 1.5f, theme_.accent_glow.with_alpha(0.55f * open_alpha * edge_ind_alpha_));
        }
    }

    // Subtle smooth scale-in/out on the workspace during open/close transition
    if (open_anim_.active && open_alpha > 0.01f) {
        float sc = lerp(0.978f, 1.0f, open_alpha);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)));
    }

    RectF ws = workspace_rect_dip();
    auto geom = grid_layout::compute_grid_geometry(board, ws);

    // 2. Empty Grid Cells & Splitters (Open mode only, Grid mode only)
    if (open_alpha > 0.02f && !board.is_board_mode) {
        for (int r = 0; r < board.grid_rows; ++r) {
            for (int c = 0; c < board.grid_columns; ++c) {
                if (grid_layout::is_cell_occupied(board.tiles, r, c)) continue;
                RectF cr = geom.cell_rect(r, c);
                bool hov = cr.contains(mouse_dip_.x, mouse_dip_.y);
                ui_draw::fill_rounded_rect(dc, cr, 12.0f, ColorF{ 1, 1, 1, (hov ? 0.13f : 0.08f) * open_alpha });
                ui_draw::stroke_rounded_rect(dc, cr, 12.0f, 1.0f, ColorF{ 1, 1, 1, (hov ? 0.25f : 0.13f) * open_alpha });

                float bsz = (board.grid_columns >= 8 || board.grid_rows >= 6) ? 36.0f : 46.0f;
                RectF plus_r{ cr.x + (cr.w - bsz) * 0.5f, cr.y + (cr.h - bsz) * 0.5f, bsz, bsz };
                ui_draw::IconId ip = ui_draw::IconId::Plus;
                ui_draw::draw_button(dc, gpu_, theme_, plus_r, "", &ip, plus_r.contains(mouse_dip_.x, mouse_dip_.y), false, false, 12.0f);
            }
        }

        // Subtle splitter hover indicators
        for (int c = 0; c < board.grid_columns - 1; ++c) {
            RectF sr = geom.v_splitter_rect(c, ws.y, ws.h);
            if (drag_v_splitter_ == c || sr.contains(mouse_dip_.x, mouse_dip_.y)) {
                ui_draw::fill_rounded_rect(dc, { sr.x + 2.5f, sr.y + 8.0f, 3.0f, sr.h - 16.0f }, 1.5f, theme_.accent_glow.with_alpha(0.6f * open_alpha));
            }
        }
        for (int r = 0; r < board.grid_rows - 1; ++r) {
            RectF sr = geom.h_splitter_rect(r, ws.x, ws.w);
            if (drag_h_splitter_ == r || sr.contains(mouse_dip_.x, mouse_dip_.y)) {
                ui_draw::fill_rounded_rect(dc, { sr.x + 8.0f, sr.y + 2.5f, sr.w - 16.0f, 3.0f }, 1.5f, theme_.accent_glow.with_alpha(0.6f * open_alpha));
            }
        }
    } else if (open_alpha > 0.02f && board.is_board_mode && board.tiles.empty()) {
        ui_draw::draw_text(dc, gpu_,
            "Режим доски — дважды кликните в любом месте или нажмите «+», чтобы добавить окно или виджет.\n"
            "Перемещайте ячейку за любую точку с зажатым Пробелом; тяните за любой край, чтобы изменить размер.",
            ws.inset(60.0f, 60.0f), 13.5f, theme_.text_muted.with_alpha(open_alpha),
            FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }

    // 3. Tile Cards (sorted by z_index so free cards stack cleanly)
    std::vector<const TileItem*> ordered;
    ordered.reserve(board.tiles.size());
    for (const auto& t : board.tiles) ordered.push_back(&t);
    std::stable_sort(ordered.begin(), ordered.end(), [](const TileItem* a, const TileItem* b) {
        if (a->is_free_positioned != b->is_free_positioned) return !a->is_free_positioned;
        return a->z_index < b->z_index;
    });

    for (const auto* tile : ordered) {
        RectF r = grid_layout::compute_tile_rect(board, geom, *tile, ws);
        if (r.w < 20.0f || r.h < 20.0f) continue;

        float tile_alpha = 1.0f;
        if (!is_open_) {
            if (tile->kind == TileKind::Window) continue; // Live windows handle their own LWA_ALPHA
            int eff = tile->effective_hidden_opacity(cfg_.hidden_opacity);
            if (eff <= 0) continue;
            tile_alpha = eff / 100.0f;
        }

        bool is_drag = (!drag_tile_id_.empty() && drag_tile_id_ == tile->id);
        ColorF border_col = is_drag ? theme_.accent_glow : theme_.border_subtle.with_alpha(theme_.border_subtle.a * tile_alpha);
        float border_w = is_drag ? 2.0f : 1.0f;

        if (tile->kind == TileKind::Window) {
            if (tile->window_handle) {
                // While live-dragging a window, TileChromeWindow renders the synced border above it
                // so OverlayWindow avoids costly fullscreen redraws on every mouse move.
                if (is_drag && drag_is_live_) continue;
                // Live docked window sits above OverlayWindow; draw subtle hairline backing frame
                ui_draw::stroke_rounded_rect(dc, r, 12.0f, border_w, border_col);
            } else {
                // Unbound window placeholder (rebind in 1 click)
                ui_draw::fill_rounded_rect(dc, r, 12.0f, theme_.surface_card.with_alpha(theme_.surface_card.a * tile_alpha));
                ui_draw::stroke_rounded_rect(dc, r, 12.0f, border_w, border_col);
                std::string hint = tile->last_process_name.empty() ? tile->title : tile->last_process_name;
                ui_draw::draw_text(dc, gpu_, "Окно не привязано: " + hint + "\nКликните, чтобы выбрать окно",
                                   r.inset(16, 16), 12.5f, theme_.text_secondary, FontStyleKey::Regular,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            }
            continue;
        }
        // Widget tiles are hosted in dedicated Z-ordered WidgetTileWindow instances above OverlayWindow.
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

LRESULT OverlayWindow::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_MOUSEACTIVATE: {
            handled = true;
            return MA_NOACTIVATE;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wparam) != WA_INACTIVE && is_open_ && cb_.on_overlay_activated) {
                cb_.on_overlay_activated();
            }
            break;
        }
        case WM_HOTKEY: {
            handled = true;
            if (cb_.on_hotkey) cb_.on_hotkey(static_cast<int>(wparam));
            return 0;
        }
        case kMsgTray: {
            handled = true;
            if (cb_.on_tray_event) cb_.on_tray_event(static_cast<UINT>(lparam));
            return 0;
        }
        case kMsgAudioChanged: {
            handled = true;
            if (cb_.on_audio_changed) cb_.on_audio_changed();
            invalidate();
            return 0;
        }
        case kMsgClearHover: {
            handled = true;
            hover_clear_posted_ = false;
            return 0;
        }
        case kMsgDragMove: {
            handled = true;
            if (cb_.on_drag_move_tick) cb_.on_drag_move_tick();
            return 0;
        }
        case kMsgGlobalMouseMove: {
            handled = true;
            if (cb_.on_global_mouse_move_tick) cb_.on_global_mouse_move_tick();
            return 0;
        }
        case kMsgUpdateEvent: {
            handled = true;
            if (cb_.on_update_event) cb_.on_update_event();
            return 0;
        }
        case kMsgDeferredStartup: {
            handled = true;
            if (cb_.on_deferred_startup) cb_.on_deferred_startup();
            return 0;
        }
        case kMsgPluginStoreEvent: {
            handled = true;
            if (cb_.on_plugin_store_event) cb_.on_plugin_store_event();
            return 0;
        }
        case kMsgSyncZOrder: {
            handled = true;
            if (cb_.on_sync_zorder) cb_.on_sync_zorder();
            return 0;
        }
        case WM_COPYDATA: {
            auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
            if (cds && cds->dwData == uri_protocol::kCopyDataOvergridUri &&
                cds->lpData && cds->cbData > 0 && cds->cbData <= 2048) {
                handled = true;
                std::string uri(reinterpret_cast<const char*>(cds->lpData), cds->cbData);
                if (cb_.on_uri_received) cb_.on_uri_received(uri);
                return TRUE;
            }
            break;
        }
        case WM_DISPLAYCHANGE: {
            if (cb_.on_display_changed) cb_.on_display_changed();
            break;
        }
        case WM_QUERYENDSESSION:
        case WM_ENDSESSION: {
            if (cb_.on_session_ending) cb_.on_session_ending();
            break;
        }
        case WM_KEYDOWN: {
            if (cb_.on_key_down) {
                cb_.on_key_down(wparam);
                handled = true;
                return 0;
            }
            break;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lparam) == HTCLIENT && is_open_) {
                auto& board = cfg_.active_board();
                if (!board.is_board_mode) {
                    auto ws = workspace_rect_dip();
                    auto geom = grid_layout::compute_grid_geometry(board, ws);
                    for (int c = 0; c < board.grid_columns - 1; ++c) {
                        if (drag_v_splitter_ == c || geom.v_splitter_rect(c, ws.y, ws.h).contains(mouse_dip_.x, mouse_dip_.y)) {
                            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                            handled = true;
                            return TRUE;
                        }
                    }
                    for (int r = 0; r < board.grid_rows - 1; ++r) {
                        if (drag_h_splitter_ == r || geom.h_splitter_rect(r, ws.x, ws.w).contains(mouse_dip_.x, mouse_dip_.y)) {
                            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                            handled = true;
                            return TRUE;
                        }
                    }
                }
            }
            break;
        }
        case WM_MOUSEMOVE: {
            if (!is_open_) break;
            handled = true;
            if (!tracking_mouse_) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd_, 0 };
                TrackMouseEvent(&tme);
                tracking_mouse_ = true;
            }
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };

            auto& board = cfg_.active_board();
            if (drag_v_splitter_ >= 0 && drag_v_splitter_ + 1 < board.grid_columns) {
                float delta = mouse_dip_.x - drag_split_start_pos_;
                double sum = drag_weight_a_ + drag_weight_b_;
                double frac = std::clamp((drag_weight_a_ / sum) + (delta / std::max(40.0f, drag_split_span_px_)), 0.12, 0.88);
                board.column_weights[drag_v_splitter_] = sum * frac;
                board.column_weights[drag_v_splitter_ + 1] = sum * (1.0 - frac);
                sync_notes_editors();
                if (cb_.on_splitter_dragged) cb_.on_splitter_dragged();
                invalidate();
                return 0;
            }
            if (drag_h_splitter_ >= 0 && drag_h_splitter_ + 1 < board.grid_rows) {
                float delta = mouse_dip_.y - drag_split_start_pos_;
                double sum = drag_weight_a_ + drag_weight_b_;
                double frac = std::clamp((drag_weight_a_ / sum) + (delta / std::max(40.0f, drag_split_span_px_)), 0.12, 0.88);
                board.row_weights[drag_h_splitter_] = sum * frac;
                board.row_weights[drag_h_splitter_ + 1] = sum * (1.0 - frac);
                sync_notes_editors();
                if (cb_.on_splitter_dragged) cb_.on_splitter_dragged();
                invalidate();
                return 0;
            }

            uint64_t sig = compute_hover_sig(mouse_dip_);
            if (sig != last_hover_sig_) {
                last_hover_sig_ = sig;
                invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            handled = true;
            tracking_mouse_ = false;
            if (drag_v_splitter_ < 0 && drag_h_splitter_ < 0 && mouse_dip_.x > -500.0f) {
                mouse_dip_ = { -1000.0f, -1000.0f };
                if (last_hover_sig_ != 0) {
                    last_hover_sig_ = 0;
                    invalidate();
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!is_open_) break;
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (cb_.on_backdrop_click) cb_.on_backdrop_click();

            auto& board = cfg_.active_board();
            auto ws = workspace_rect_dip();
            auto geom = grid_layout::compute_grid_geometry(board, ws);

            // 1. Check splitters first in Grid mode
            if (!board.is_board_mode) {
                for (int c = 0; c < board.grid_columns - 1; ++c) {
                    if (geom.v_splitter_rect(c, ws.y, ws.h).contains(mouse_dip_.x, mouse_dip_.y)) {
                        drag_v_splitter_ = c;
                        drag_weight_a_ = board.column_weights[c];
                        drag_weight_b_ = board.column_weights[c + 1];
                        drag_split_start_pos_ = mouse_dip_.x;
                        drag_split_span_px_ = geom.col_w[c] + geom.col_w[c + 1];
                        SetCapture(hwnd_);
                        return 0;
                    }
                }
                for (int r = 0; r < board.grid_rows - 1; ++r) {
                    if (geom.h_splitter_rect(r, ws.x, ws.w).contains(mouse_dip_.x, mouse_dip_.y)) {
                        drag_h_splitter_ = r;
                        drag_weight_a_ = board.row_weights[r];
                        drag_weight_b_ = board.row_weights[r + 1];
                        drag_split_start_pos_ = mouse_dip_.y;
                        drag_split_span_px_ = geom.row_h[r] + geom.row_h[r + 1];
                        SetCapture(hwnd_);
                        return 0;
                    }
                }
            }

            // 2. Hit-test tiles (front-most first)
            for (auto it = board.tiles.rbegin(); it != board.tiles.rend(); ++it) {
                RectF tr = grid_layout::compute_tile_rect(board, geom, *it, ws);
                if (!tr.contains(mouse_dip_.x, mouse_dip_.y)) continue;

                if (it->kind == TileKind::Window && !it->window_handle) {
                    if (cb_.on_rebind_window_click) cb_.on_rebind_window_click(it->id);
                    return 0;
                }
                if (it->kind == TileKind::MediaWidget || it->kind == TileKind::TimerWidget) {
                    if (widgets_.handle_mouse_down(*it, tr, mouse_dip_)) {
                        if (it->kind == TileKind::MediaWidget) SetCapture(hwnd_);
                        invalidate();
                        return 0;
                    }
                }
                if (it->kind == TileKind::PluginWidget) {
                    if (const auto* pw = plugins_.find_widget(it->plugin_widget_type_id); pw && pw->on_click) {
                        std::string pid = pw->plugin_id;
                        auto fn = pw->on_click;
                        auto ud = pw->user_data;
                        int clicked = 0;
                        DWORD exc_code = 0;
                        auto invoke_click = [&](const char* tid, float lx, float ly, float w, float h) -> bool {
                            __try {
                                clicked = fn(tid, lx, ly, w, h, ud);
                                return true;
                            } __except (exc_code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
                                return false;
                            }
                        };
                        bool ok = true;
                        {
                            crash_guard::PluginCallScope scope(pid.c_str());
                            ok = invoke_click(it->id.c_str(), mouse_dip_.x - tr.x, mouse_dip_.y - tr.y, tr.w, tr.h);
                        }
                        if (!ok) {
                            char buf[96]{};
                            std::snprintf(buf, sizeof(buf), "Сбой в клике по виджету (0x%08lX)", static_cast<unsigned long>(exc_code));
                            plugins_.report_runtime_fault(pid, buf);
                        } else if (clicked) {
                            invalidate();
                        }
                    }
                    return 0;
                }
                return 0;
            }

            // 3. Empty grid cell click -> open picker for that cell
            if (!board.is_board_mode) {
                for (int r = 0; r < board.grid_rows; ++r) {
                    for (int c = 0; c < board.grid_columns; ++c) {
                        if (grid_layout::is_cell_occupied(board.tiles, r, c)) continue;
                        if (geom.cell_rect(r, c).contains(mouse_dip_.x, mouse_dip_.y)) {
                            if (cb_.on_empty_cell_click) cb_.on_empty_cell_click(r, c);
                            return 0;
                        }
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            if (!is_open_) break;
            if (cfg_.active_board().is_board_mode && cb_.on_board_double_click) {
                handled = true;
                mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                               static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
                RectF ws = workspace_rect_dip();
                cb_.on_board_double_click(mouse_dip_.x - ws.x, mouse_dip_.y - ws.y);
                return 0;
            }
            // In Grid mode, treat double-clicks as rapid clicks so empty cell / rebind clicks always register
            return handle_message(WM_LBUTTONDOWN, wparam, lparam, handled);
        }
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            widgets_.handle_mouse_up();
            if (drag_v_splitter_ >= 0 || drag_h_splitter_ >= 0) {
                handled = true;
                drag_v_splitter_ = -1;
                drag_h_splitter_ = -1;
                if (GetCapture() == hwnd_) ReleaseCapture();
                if (cb_.on_splitter_drag_end) cb_.on_splitter_drag_end();
                invalidate();
                return 0;
            }
            if (GetCapture() == hwnd_) ReleaseCapture();
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
