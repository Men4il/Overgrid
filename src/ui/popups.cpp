#include "ui/popups.hpp"
#include "core/config_store.hpp"
#include "core/crash_guard.hpp"
#include "render/ui_draw.hpp"
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace overgrid {

// ============================================================================
// TileBubblePopup
// ============================================================================
TileBubblePopup::TileBubblePopup(GpuContext& gpu, const ThemePalette& theme, PluginManager& plugins)
    : DCompWindow(gpu), theme_(theme), plugins_(plugins) {}

bool TileBubblePopup::create(HINSTANCE hinst) {
    return create_window(
        hinst,
        L"OvergridNativeTileBubble",
        L"Tile Settings",
        WS_POPUP,
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        0, 0, 320, 340);
}

void TileBubblePopup::open_for_tile(BoardConfig& board, TileItem& tile, float cur_w, float cur_h,
                                    int global_opacity, const MonitorInfo& mon, POINT anchor_px, Callbacks cb) {
    board_ = &board;
    tile_ = &tile;
    cur_w_ = cur_w;
    cur_h_ = cur_h;
    global_opacity_ = global_opacity;
    cb_ = std::move(cb);
    mouse_entered_ = false;
    dragging_slider_ = false;
    opened_sec_ = now_seconds();

    bool has_spans = !tile.is_free_positioned;
    bool has_plugin_acts = !plugins_.tile_actions().empty();
    float w_dip = 328.0f;
    float h_dip = 258.0f + (has_spans ? 64.0f : 0.0f) + (has_plugin_acts ? 38.0f : 0.0f);

    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));

    int tx = anchor_px.x - pw + static_cast<int>(std::lround(24.0f * mon.dpi_scale));
    int ty = anchor_px.y + static_cast<int>(std::lround(4.0f * mon.dpi_scale));
    int pad = static_cast<int>(std::lround(8.0f * mon.dpi_scale));

    if (tx < mon.bounds.left + pad) tx = mon.bounds.left + pad;
    if (tx + pw > mon.bounds.right - pad) tx = mon.bounds.right - pw - pad;
    if (ty + ph > mon.bounds.bottom - pad) ty = std::max<int>(mon.bounds.top + pad, anchor_px.y - ph - 28);

    set_bounds(tx, ty, pw, ph, mon.dpi_scale, HWND_TOPMOST);
    closing_ = false;
    anim_active_ = true;
    anim_start_ = now_seconds();
    anim_from_ = 0.0f;
    anim_to_ = 1.0f;
    anim_t_ = 0.0f;
    show(false);
    SetTimer(hwnd_, kHoverCheckTimer, 110, nullptr);
    invalidate();
}

void TileBubblePopup::close_bubble(bool immediate) {
    if (!is_visible()) return;
    KillTimer(hwnd_, kHoverCheckTimer);
    dragging_slider_ = false;
    if (immediate) {
        anim_active_ = false;
        closing_ = false;
        anim_t_ = 0.0f;
        hide();
        board_ = nullptr;
        tile_ = nullptr;
        if (cb_.on_closed) cb_.on_closed();
        return;
    }
    if (closing_) return;
    closing_ = true;
    anim_active_ = true;
    anim_start_ = now_seconds();
    anim_from_ = anim_t_;
    anim_to_ = 0.0f;
    invalidate();
}

bool TileBubblePopup::tick(double now_sec) {
    if (!anim_active_) return false;
    double dur = closing_ ? 0.18 : 0.24;
    float t = static_cast<float>((now_sec - anim_start_) / dur);
    if (t >= 1.0f) {
        anim_active_ = false;
        anim_t_ = anim_to_;
        if (closing_) {
            closing_ = false;
            hide();
            board_ = nullptr;
            tile_ = nullptr;
            if (cb_.on_closed) cb_.on_closed();
        }
    } else {
        float e = closing_ ? ease_in_out_cubic(t) : ease_out_quint(t);
        anim_t_ = lerp(anim_from_, anim_to_, e);
    }
    invalidate();
    return anim_active_;
}

bool TileBubblePopup::contains_screen_point(int sx, int sy) const {
    if (!is_visible()) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd_, &rc)) return false;
    return sx >= rc.left && sx <= rc.right && sy >= rc.top && sy <= rc.bottom;
}

void TileBubblePopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    clicks_.clear();
    if (!board_ || !tile_ || anim_t_ <= 0.01f) return;

    float sc = lerp(0.94f, 1.0f, anim_t_);
    float dy = lerp(-10.0f, 0.0f, anim_t_);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, 0.0f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));

    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t_));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t_));

    float px = 16.0f, py = 12.0f, pw = W - 32.0f;

    auto add_btn = [&](RectF r, std::string_view label, bool active, bool danger, std::function<void()> fn, bool enabled = true) {
        if (!enabled) {
            ui_draw::fill_rounded_rect(dc, r, 8.0f, theme_.control_idle.with_alpha(0.35f));
            ui_draw::draw_text(dc, gpu_, label, r, 11.5f, theme_.text_muted, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }
        ui_draw::draw_button(dc, gpu_, theme_, r, label, nullptr, r.contains(mouse_dip_.x, mouse_dip_.y), active, danger, 8.0f, 11.5f);
        clicks_.push_back({ r, std::move(fn) });
    };

    // Title
    std::string ttl = tile_->title.empty() ? "Настройки окна" : tile_->title;
    ui_draw::draw_text(dc, gpu_, ttl, { px, py, pw, 22.0f }, 13.0f, theme_.text_primary, FontStyleKey::SemiBold);
    py += 28.0f;

    // Visible when hidden checkbox
    RectF chk_vis{ px, py, pw, 24.0f };
    ui_draw::draw_checkbox(dc, gpu_, theme_, chk_vis, "Показывать в скрытом режиме", tile_->visible_when_hidden, chk_vis.contains(mouse_dip_.x, mouse_dip_.y));
    clicks_.push_back({ chk_vis, [this] {
        tile_->visible_when_hidden = !tile_->visible_when_hidden;
        if (cb_.on_changed) cb_.on_changed();
        invalidate();
    }});
    py += 30.0f;

    // Per-tile opacity slider + reset
    int eff = tile_->hidden_opacity_override.value_or(global_opacity_);
    std::string op_lbl = !tile_->visible_when_hidden ? "Скрыто"
                       : (tile_->hidden_opacity_override ? (std::to_string(*tile_->hidden_opacity_override) + "%")
                                                         : ("Общая (" + std::to_string(global_opacity_) + "%)"));
    ui_draw::draw_text(dc, gpu_, "Прозрачность: " + op_lbl, { px, py, pw - 58.0f, 20.0f }, 11.5f, theme_.text_secondary);
    add_btn({ px + pw - 54.0f, py - 2.0f, 54.0f, 22.0f }, "Сброс", false, false, [this] {
        tile_->hidden_opacity_override.reset();
        if (cb_.on_changed) cb_.on_changed();
        invalidate();
    }, tile_->visible_when_hidden && tile_->hidden_opacity_override.has_value());
    py += 22.0f;

    opacity_slider_r_ = { px, py, pw, 24.0f };
    ui_draw::draw_slider(dc, theme_, opacity_slider_r_, eff / 100.0f,
                         opacity_slider_r_.contains(mouse_dip_.x, mouse_dip_.y), !tile_->visible_when_hidden);
    py += 30.0f;

    // Anchor to screen checkbox
    bool anchored = board_->is_tile_anchored(*tile_);
    RectF chk_anc{ px, py, pw, 24.0f };
    ui_draw::draw_checkbox(dc, gpu_, theme_, chk_anc, "⚓ Энкоринг к границам экрана", anchored, chk_anc.contains(mouse_dip_.x, mouse_dip_.y));
    clicks_.push_back({ chk_anc, [this] {
        tile_->anchor_override = !board_->is_tile_anchored(*tile_);
        if (cb_.on_anchor_changed) cb_.on_anchor_changed();
        invalidate();
    }});
    py += 32.0f;

    // Exact Size row (- / + for W and H + Auto)
    int w_val = static_cast<int>(std::lround(tile_->custom_width.value_or(cur_w_)));
    int h_val = static_cast<int>(std::lround(tile_->custom_height.value_or(cur_h_)));
    ui_draw::draw_text(dc, gpu_, "Размер:", { px, py, 54.0f, 28.0f }, 11.5f, theme_.text_secondary);
    add_btn({ px + 54.0f, py, 24.0f, 26.0f }, "-", false, false, [this, w_val, h_val] {
        tile_->custom_width = std::max(120, w_val - 30);
        if (!tile_->custom_height) tile_->custom_height = h_val;
        if (cb_.on_size_changed) cb_.on_size_changed();
        invalidate();
    });
    ui_draw::draw_text(dc, gpu_, std::to_string(w_val), { px + 78.0f, py, 36.0f, 26.0f }, 11.5f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
    add_btn({ px + 114.0f, py, 24.0f, 26.0f }, "+", false, false, [this, w_val, h_val] {
        tile_->custom_width = std::min(3840, w_val + 30);
        if (!tile_->custom_height) tile_->custom_height = h_val;
        if (cb_.on_size_changed) cb_.on_size_changed();
        invalidate();
    });

    ui_draw::draw_text(dc, gpu_, "×", { px + 138.0f, py, 14.0f, 26.0f }, 12.0f, theme_.text_muted, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);
    add_btn({ px + 152.0f, py, 24.0f, 26.0f }, "-", false, false, [this, w_val, h_val] {
        if (!tile_->custom_width) tile_->custom_width = w_val;
        tile_->custom_height = std::max(90, h_val - 30);
        if (cb_.on_size_changed) cb_.on_size_changed();
        invalidate();
    });
    ui_draw::draw_text(dc, gpu_, std::to_string(h_val), { px + 176.0f, py, 36.0f, 26.0f }, 11.5f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
    add_btn({ px + 212.0f, py, 24.0f, 26.0f }, "+", false, false, [this, w_val, h_val] {
        if (!tile_->custom_width) tile_->custom_width = w_val;
        tile_->custom_height = std::min(2160, h_val + 30);
        if (cb_.on_size_changed) cb_.on_size_changed();
        invalidate();
    });
    if (!tile_->is_free_positioned) {
        add_btn({ px + 242.0f, py, 52.0f, 26.0f }, "Авто", false, false, [this] {
            tile_->custom_width.reset();
            tile_->custom_height.reset();
            if (cb_.on_size_changed) cb_.on_size_changed();
            invalidate();
        });
    }
    py += 36.0f;

    // Grid Span controls (when docked in grid)
    if (!tile_->is_free_positioned) {
        ui_draw::draw_text(dc, gpu_, "Объединение ячеек сетки:", { px, py, pw, 18.0f }, 11.5f, theme_.text_secondary);
        py += 22.0f;
        float bw = (pw - 25.0f) / 6.0f;
        add_btn({ px, py, bw, 28.0f }, "←", false, false, [this] { tile_->col--; tile_->col_span++; if (cb_.on_spans_changed) cb_.on_spans_changed(); invalidate(); }, grid_layout::can_expand_left(*board_, *tile_));
        add_btn({ px + (bw + 5) * 1, py, bw, 28.0f }, "-Ш", false, false, [this] { tile_->col_span--; if (cb_.on_spans_changed) cb_.on_spans_changed(); invalidate(); }, grid_layout::can_shrink_width(*tile_));
        add_btn({ px + (bw + 5) * 2, py, bw, 28.0f }, "→", false, false, [this] { tile_->col_span++; if (cb_.on_spans_changed) cb_.on_spans_changed(); invalidate(); }, grid_layout::can_expand_right(*board_, *tile_));
        add_btn({ px + (bw + 5) * 3, py, bw, 28.0f }, "↑", false, false, [this] { tile_->row--; tile_->row_span++; if (cb_.on_spans_changed) cb_.on_spans_changed(); invalidate(); }, grid_layout::can_expand_up(*board_, *tile_));
        add_btn({ px + (bw + 5) * 4, py, bw, 28.0f }, "-В", false, false, [this] { tile_->row_span--; if (cb_.on_spans_changed) cb_.on_spans_changed(); invalidate(); }, grid_layout::can_shrink_height(*tile_));
        add_btn({ px + (bw + 5) * 5, py, bw, 28.0f }, "↓", false, false, [this] { tile_->row_span++; if (cb_.on_spans_changed) cb_.on_spans_changed(); invalidate(); }, grid_layout::can_expand_down(*board_, *tile_));
        py += 38.0f;
    }

    // Contextual Quick Actions
    float qx = px;
    if (tile_->kind == TileKind::Window) {
        if (tile_->window_handle) {
            add_btn({ qx, py, 136.0f, 30.0f }, "Фокус на окно", true, false, [this] { if (cb_.on_focus_window) cb_.on_focus_window(); close_bubble(); });
            qx += 144.0f;
        } else {
            add_btn({ qx, py, 148.0f, 30.0f }, "Привязать окно", true, false, [this] { if (cb_.on_rebind_window) cb_.on_rebind_window(); close_bubble(); });
            qx += 156.0f;
        }
    }
    if (tile_->is_free_positioned && !board_->is_board_mode) {
        add_btn({ qx, py, 136.0f, 30.0f }, "Вернуть в сетку", false, false, [this] { if (cb_.on_snap_to_grid) cb_.on_snap_to_grid(); close_bubble(); });
    }
    py += 36.0f;

    // Plugin custom tile actions
    float ax = px;
    for (const auto& act : plugins_.tile_actions()) {
        bool matches = (tile_->kind == TileKind::Window) ? act.for_windows : act.for_widgets;
        if (!matches) continue;
        std::string lbl = act.icon + " " + act.tooltip;
        float aw = std::min(pw - (ax - px), 140.0f);
        if (aw < 60.0f) break;
        auto fn = act.on_click;
        auto ud = act.user_data;
        std::string pid = act.plugin_id;
        add_btn({ ax, py, aw, 28.0f }, lbl, false, false, [this, fn, ud, pid] {
            if (fn && cb_.get_snapshot) {
                auto snap = cb_.get_snapshot();
                DWORD exc_code = 0;
                auto run_seh = [&]() -> bool {
                    __try {
                        fn(&snap, ud);
                        return true;
                    } __except (exc_code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
                        return false;
                    }
                };
                bool ok = true;
                {
                    crash_guard::PluginCallScope scope(pid.c_str());
                    ok = run_seh();
                }
                if (!ok) {
                    char buf[96]{};
                    std::snprintf(buf, sizeof(buf), "Сбой в действии ячейки (0x%08lX)", static_cast<unsigned long>(exc_code));
                    plugins_.report_runtime_fault(pid, buf);
                }
            }
        });
        ax += aw + 6.0f;
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

LRESULT TileBubblePopup::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_TIMER: {
            if (wparam == kHoverCheckTimer) {
                handled = true;
                if (dragging_slider_ || (GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return 0;
                POINT pt{};
                GetCursorPos(&pt);
                RECT rc{};
                GetWindowRect(hwnd_, &rc);
                int pad = static_cast<int>(std::lround(16.0f * dpi_scale_));
                int top_pad = static_cast<int>(std::lround(36.0f * dpi_scale_));
                bool inside = pt.x >= rc.left - pad && pt.x <= rc.right + pad &&
                              pt.y >= rc.top - top_pad && pt.y <= rc.bottom + pad;
                if (inside) {
                    mouse_entered_ = true;
                    return 0;
                }
                double grace = mouse_entered_ ? 0.20 : 0.70;
                if (now_seconds() - opened_sec_ >= grace) {
                    close_bubble();
                }
                return 0;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            handled = true;
            mouse_entered_ = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (dragging_slider_ && tile_) {
                float t = std::clamp((mouse_dip_.x - (opacity_slider_r_.x + 8.0f)) / std::max(4.0f, opacity_slider_r_.w - 16.0f), 0.0f, 1.0f);
                tile_->hidden_opacity_override = static_cast<int>(std::lround(t * 100.0f));
                if (cb_.on_changed) cb_.on_changed();
            }
            invalidate();
            return 0;
        }
        case WM_LBUTTONDOWN: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (tile_ && tile_->visible_when_hidden && opacity_slider_r_.contains(mouse_dip_.x, mouse_dip_.y)) {
                dragging_slider_ = true;
                SetCapture(hwnd_);
                float t = std::clamp((mouse_dip_.x - (opacity_slider_r_.x + 8.0f)) / std::max(4.0f, opacity_slider_r_.w - 16.0f), 0.0f, 1.0f);
                tile_->hidden_opacity_override = static_cast<int>(std::lround(t * 100.0f));
                if (cb_.on_changed) cb_.on_changed();
                invalidate();
                return 0;
            }
            auto copy = clicks_;
            for (const auto& c : copy) {
                if (c.r.contains(mouse_dip_.x, mouse_dip_.y)) {
                    if (c.fn) c.fn();
                    return 0;
                }
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            if (dragging_slider_) {
                handled = true;
                dragging_slider_ = false;
                if (GetCapture() == hwnd_) ReleaseCapture();
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

// ============================================================================
// TilePickerPopup
// ============================================================================
TilePickerPopup::TilePickerPopup(GpuContext& gpu, const ThemePalette& theme, const PluginManager& plugins)
    : DCompWindow(gpu), theme_(theme), plugins_(plugins) {}

TilePickerPopup::~TilePickerPopup() {
    if (edit_font_) DeleteObject(edit_font_);
    if (edit_bg_brush_) DeleteObject(edit_bg_brush_);
}

bool TilePickerPopup::create(HINSTANCE hinst) {
    hinst_ = hinst;
    if (!create_window(hinst, L"OvergridNativeTilePicker", L"Добавить на доску",
                       WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST, 0, 0, 540, 560)) {
        return false;
    }
    create_search_edit();
    return true;
}

void TilePickerPopup::create_search_edit() {
    search_edit_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        16, 130, 420, 26,
        hwnd_, reinterpret_cast<HMENU>(101), hinst_, nullptr);
    edit_font_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (search_edit_ && edit_font_) SendMessageW(search_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
    edit_bg_brush_ = CreateSolidBrush(RGB(29, 29, 29));
}

void TilePickerPopup::open(const MonitorInfo& mon, const std::unordered_set<HWND>& exclude_handles,
                           bool windows_only, const std::string& initial_search,
                           std::function<void(std::optional<Result>)> on_done) {
    exclude_ = exclude_handles;
    windows_only_ = windows_only;
    on_done_ = std::move(on_done);
    selected_idx_ = -1;
    scroll_offset_ = 0;

    float w_dip = 540.0f;
    float h_dip = windows_only ? 460.0f : 560.0f;
    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));
    int px = mon.bounds.left + ((mon.bounds.right - mon.bounds.left) - pw) / 2;
    int py = mon.bounds.top + ((mon.bounds.bottom - mon.bounds.top) - ph) / 2;

    set_bounds(px, py, pw, ph, mon.dpi_scale, HWND_TOPMOST);

    if (search_edit_) {
        int ex = static_cast<int>(std::lround(20.0f * dpi_scale_));
        int ey = static_cast<int>(std::lround((windows_only ? 58.0f : 154.0f) * dpi_scale_));
        int ew = static_cast<int>(std::lround((w_dip - 134.0f) * dpi_scale_));
        int eh = static_cast<int>(std::lround(26.0f * dpi_scale_));
        MoveWindow(search_edit_, ex, ey, ew, eh, TRUE);
        SetWindowTextW(search_edit_, utf8_to_wide(initial_search).c_str());
    }

    refresh_windows();
    opening_ = true;
    anim_active_ = true;
    anim_start_ = now_seconds();
    anim_t_ = 0.0f;
    show(true);
    SetForegroundWindow(hwnd_);
    if (search_edit_) SetFocus(search_edit_);
    opening_ = false;
    invalidate();
}

bool TilePickerPopup::contains_screen_point(int sx, int sy) const {
    if (!is_visible()) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd_, &rc)) return false;
    return sx >= rc.left && sx <= rc.right && sy >= rc.top && sy <= rc.bottom;
}

bool TilePickerPopup::tick(double now_sec) {
    if (!anim_active_) return false;
    float t = static_cast<float>((now_sec - anim_start_) / 0.23);
    if (t >= 1.0f) { anim_active_ = false; anim_t_ = 1.0f; }
    else { anim_t_ = ease_out_quint(t); }
    invalidate();
    return anim_active_;
}

void TilePickerPopup::close_picker(bool emit_cancel) {
    if (!is_visible()) return;
    hide();
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    if (emit_cancel && cb) cb(std::nullopt);
}

void TilePickerPopup::refresh_windows() {
    all_windows_ = window_enumerator::get_open_windows(&exclude_);
    apply_filter();
}

void TilePickerPopup::apply_filter() {
    std::string q;
    if (search_edit_) {
        wchar_t buf[256]{};
        GetWindowTextW(search_edit_, buf, 256);
        q = wide_to_utf8(buf);
    }
    filtered_.clear();
    for (const auto& w : all_windows_) {
        if (q.empty() || icontains_utf8(w.title, q) || icontains_utf8(w.process_name, q)) {
            filtered_.push_back(w);
        }
    }
    if (selected_idx_ >= static_cast<int>(filtered_.size())) selected_idx_ = -1;
    scroll_offset_ = 0;
    invalidate();
}

void TilePickerPopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    clicks_.clear();
    row_rects_.clear();

    float sc = lerp(0.95f, 1.0f, anim_t_);
    float dy = lerp(10.0f, 0.0f, anim_t_);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));

    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t_));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t_));

    float px = 18.0f, py = 14.0f, pw = W - 36.0f;
    ui_draw::draw_text(dc, gpu_, windows_only_ ? "Привязать окно Windows" : "Добавить окно или виджет",
                       { px, py, pw - 36.0f, 26.0f }, 15.0f, theme_.text_primary, FontStyleKey::SemiBold);

    ui_draw::IconId i_close = ui_draw::IconId::Close;
    RectF b_close{ W - 44.0f, 12.0f, 28.0f, 28.0f };
    ui_draw::draw_button(dc, gpu_, theme_, b_close, "", &i_close, b_close.contains(mouse_dip_.x, mouse_dip_.y), false, true, 8.0f);
    clicks_.push_back({ b_close, [this] { close_picker(true); } });
    py += 38.0f;

    if (!windows_only_) {
        ui_draw::draw_text(dc, gpu_, "Виджеты", { px, py, pw, 18.0f }, 12.0f, theme_.text_secondary, FontStyleKey::SemiBold);
        py += 22.0f;

        float wx = px;
        auto widget_btn = [&](std::string_view label, ui_draw::IconId* ic, std::function<void()> fn) {
            RectF r{ wx, py, 108.0f, 44.0f };
            ui_draw::draw_button(dc, gpu_, theme_, r, label, ic, r.contains(mouse_dip_.x, mouse_dip_.y), false, false, 10.0f, 12.0f);
            clicks_.push_back({ r, std::move(fn) });
            wx += 116.0f;
        };

        ui_draw::IconId im = ui_draw::IconId::Media;
        ui_draw::IconId in = ui_draw::IconId::Notes;
        ui_draw::IconId it = ui_draw::IconId::Timer;
        widget_btn("Медиа", &im, [this] {
            auto cb = std::move(on_done_); on_done_ = nullptr; hide();
            if (cb) cb(Result{ TileKind::MediaWidget });
        });
        widget_btn("Заметки", &in, [this] {
            auto cb = std::move(on_done_); on_done_ = nullptr; hide();
            if (cb) cb(Result{ TileKind::NotesWidget });
        });
        widget_btn("Таймер", &it, [this] {
            auto cb = std::move(on_done_); on_done_ = nullptr; hide();
            if (cb) cb(Result{ TileKind::TimerWidget });
        });

        for (const auto& pw_item : plugins_.widgets()) {
            if (wx + 108.0f > px + pw) break;
            auto captured = pw_item;
            widget_btn(pw_item.display_name, nullptr, [this, captured] {
                auto cb = std::move(on_done_); on_done_ = nullptr; hide();
                if (cb) {
                    Result res;
                    res.kind = TileKind::PluginWidget;
                    res.plugin_widget_type_id = captured.full_type_id;
                    res.plugin_widget_name = captured.display_name;
                    res.plugin_default_w = captured.default_width;
                    res.plugin_default_h = captured.default_height;
                    cb(std::move(res));
                }
            });
        }
        py += 58.0f;
    }

    // Search bar border (native EDIT sits inside) + Refresh button
    RectF search_box{ px, py, pw - 96.0f, 34.0f };
    ui_draw::fill_rounded_rect(dc, search_box, 9.0f, theme_.input_bg);
    ui_draw::stroke_rounded_rect(dc, search_box, 9.0f, 1.0f, theme_.border_subtle);

    RectF b_ref{ search_box.right() + 8.0f, py, 88.0f, 34.0f };
    ui_draw::draw_button(dc, gpu_, theme_, b_ref, "Обновить", nullptr, b_ref.contains(mouse_dip_.x, mouse_dip_.y), false);
    clicks_.push_back({ b_ref, [this] { refresh_windows(); } });
    py += 44.0f;

    // Windows list
    float list_bottom = H - 56.0f;
    RectF list_r{ px, py, pw, std::max(60.0f, list_bottom - py) };
    ui_draw::fill_rounded_rect(dc, list_r, 12.0f, theme_.surface_card);
    ui_draw::stroke_rounded_rect(dc, list_r, 12.0f, 1.0f, theme_.border_subtle);

    float row_h = 34.0f;
    int max_vis = std::max(1, static_cast<int>((list_r.h - 8.0f) / row_h));
    scroll_offset_ = std::clamp(scroll_offset_, 0, std::max(0, static_cast<int>(filtered_.size()) - max_vis));

    if (filtered_.empty()) {
        ui_draw::draw_text(dc, gpu_, "Открытые окна не найдены", list_r, 12.5f, theme_.text_muted,
                           FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        float ry = list_r.y + 4.0f;
        for (int i = scroll_offset_; i < static_cast<int>(filtered_.size()) && (i - scroll_offset_) < max_vis; ++i) {
            RectF rr{ list_r.x + 6.0f, ry, list_r.w - 12.0f, row_h - 3.0f };
            bool sel = (i == selected_idx_);
            bool hov = rr.contains(mouse_dip_.x, mouse_dip_.y);
            if (sel) ui_draw::fill_rounded_rect(dc, rr, 8.0f, theme_.accent_primary);
            else if (hov) ui_draw::fill_rounded_rect(dc, rr, 8.0f, theme_.control_hover);
            ui_draw::draw_text(dc, gpu_, filtered_[i].display_label(), rr.inset(10.0f, 0.0f), 12.0f,
                               theme_.text_primary, sel ? FontStyleKey::SemiBold : FontStyleKey::Regular);
            row_rects_.push_back({ rr, i });
            ry += row_h;
        }
    }

    // Bottom buttons
    RectF b_ok{ W - 224.0f, H - 46.0f, 112.0f, 34.0f };
    RectF b_can{ W - 104.0f, H - 46.0f, 86.0f, 34.0f };
    ui_draw::draw_button(dc, gpu_, theme_, b_ok, "Добавить", nullptr, b_ok.contains(mouse_dip_.x, mouse_dip_.y), true);
    ui_draw::draw_button(dc, gpu_, theme_, b_can, "Отмена", nullptr, b_can.contains(mouse_dip_.x, mouse_dip_.y), false);
    clicks_.push_back({ b_ok, [this] {
        if (selected_idx_ >= 0 && selected_idx_ < static_cast<int>(filtered_.size())) {
            auto win = filtered_[selected_idx_];
            auto cb = std::move(on_done_); on_done_ = nullptr; hide();
            if (cb) cb(Result{ TileKind::Window, win });
        }
    }});
    clicks_.push_back({ b_can, [this] { close_picker(true); } });
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

LRESULT TilePickerPopup::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_CTLCOLOREDIT: {
            handled = true;
            HDC hdc = reinterpret_cast<HDC>(wparam);
            SetTextColor(hdc, RGB(240, 240, 240));
            SetBkColor(hdc, RGB(29, 29, 29));
            return reinterpret_cast<LRESULT>(edit_bg_brush_);
        }
        case WM_COMMAND: {
            if (HIWORD(wparam) == EN_CHANGE && LOWORD(wparam) == 101) {
                handled = true;
                apply_filter();
                return 0;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            invalidate();
            return 0;
        }
        case WM_LBUTTONDOWN: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            for (const auto& [rr, idx] : row_rects_) {
                if (rr.contains(mouse_dip_.x, mouse_dip_.y)) {
                    selected_idx_ = idx;
                    invalidate();
                    return 0;
                }
            }
            auto copy = clicks_;
            for (const auto& c : copy) {
                if (c.r.contains(mouse_dip_.x, mouse_dip_.y)) {
                    if (c.fn) c.fn();
                    return 0;
                }
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            for (const auto& [rr, idx] : row_rects_) {
                if (rr.contains(mouse_dip_.x, mouse_dip_.y) && idx < static_cast<int>(filtered_.size())) {
                    auto win = filtered_[idx];
                    auto cb = std::move(on_done_); on_done_ = nullptr; hide();
                    if (cb) cb(Result{ TileKind::Window, win });
                    return 0;
                }
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            handled = true;
            int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            scroll_offset_ = std::max(0, scroll_offset_ + (delta > 0 ? -1 : 1));
            invalidate();
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wparam) == WA_INACTIVE && !opening_ && is_visible()) {
                HWND other = reinterpret_cast<HWND>(lparam);
                if (!other || (other != hwnd_ && !IsChild(hwnd_, other))) {
                    close_picker(true);
                }
            }
            break;
        }
        case WM_KEYDOWN: {
            if (wparam == VK_ESCAPE) {
                handled = true;
                close_picker(true);
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

// ============================================================================
// PluginManagerPopup
// ============================================================================
PluginManagerPopup::PluginManagerPopup(GpuContext& gpu, const ThemePalette& theme, PluginManager& plugins)
    : DCompWindow(gpu), theme_(theme), plugins_(plugins) {}

bool PluginManagerPopup::create(HINSTANCE hinst) {
    bool ok = create_window(hinst, L"OvergridNativePluginMgr", L"Менеджер плагинов",
                            WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_ACCEPTFILES, 0, 0, 680, 520);
    if (ok) DragAcceptFiles(hwnd_, TRUE);
    return ok;
}

void PluginManagerPopup::open(const MonitorInfo& mon, std::function<void(const std::string&, const std::string&)> notify,
                              std::function<void()> on_closed) {
    notify_ = std::move(notify);
    on_closed_ = std::move(on_closed);
    plugins_.discover_plugins();

    float w_dip = 680.0f, h_dip = 520.0f;
    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));
    int px = mon.bounds.left + ((mon.bounds.right - mon.bounds.left) - pw) / 2;
    int py = mon.bounds.top + ((mon.bounds.bottom - mon.bounds.top) - ph) / 2;

    set_bounds(px, py, pw, ph, mon.dpi_scale, HWND_TOPMOST);
    anim_active_ = true;
    anim_start_ = now_seconds();
    anim_t_ = 0.0f;
    show(true);
    SetForegroundWindow(hwnd_);
    invalidate();
}

bool PluginManagerPopup::tick(double now_sec) {
    if (!anim_active_) return false;
    float t = static_cast<float>((now_sec - anim_start_) / 0.23);
    if (t >= 1.0f) { anim_active_ = false; anim_t_ = 1.0f; }
    else { anim_t_ = ease_out_quint(t); }
    invalidate();
    return anim_active_;
}

void PluginManagerPopup::close_dialog() {
    if (!is_visible()) return;
    hide();
    release_gpu_resources();
    if (on_closed_) on_closed_();
}

void PluginManagerPopup::browse_and_install() {
    wchar_t file_buf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Плагины Overgrid (*.goplugin;*.zip)\0*.goplugin;*.zip\0Все файлы (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        std::string msg;
        plugins_.install_archive_or_folder(file_buf, msg);
        if (notify_) notify_("Установка плагина", msg);
        invalidate();
    }
}

void PluginManagerPopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    clicks_.clear();
    float sc = lerp(0.95f, 1.0f, anim_t_);
    float dy = lerp(10.0f, 0.0f, anim_t_);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));
    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t_));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t_));

    float px = 18.0f, py = 14.0f, pw = W - 36.0f;
    ui_draw::draw_text(dc, gpu_, "Менеджер плагинов (перетащите .goplugin / .zip сюда)",
                       { px, py, pw - 36.0f, 26.0f }, 14.5f, theme_.text_primary, FontStyleKey::SemiBold);

    ui_draw::IconId i_close = ui_draw::IconId::Close;
    RectF b_close{ W - 44.0f, 12.0f, 28.0f, 28.0f };
    ui_draw::draw_button(dc, gpu_, theme_, b_close, "", &i_close, b_close.contains(mouse_dip_.x, mouse_dip_.y), false, true, 8.0f);
    clicks_.push_back({ b_close, [this] { close_dialog(); } });
    py += 38.0f;

    auto add_btn = [&](RectF r, std::string_view label, bool active, bool danger, std::function<void()> fn) {
        ui_draw::draw_button(dc, gpu_, theme_, r, label, nullptr, r.contains(mouse_dip_.x, mouse_dip_.y), active, danger, 9.0f, 11.5f);
        clicks_.push_back({ r, std::move(fn) });
    };

    // Toolbar
    add_btn({ px, py, 168.0f, 32.0f }, "Загрузить (.goplugin)", true, false, [this] { browse_and_install(); });
    add_btn({ px + 176.0f, py, 136.0f, 32.0f }, "Открыть папку", false, false, [this] {
        ShellExecuteW(nullptr, L"open", ConfigStore::plugins_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
    add_btn({ px + 320.0f, py, 102.0f, 32.0f }, "Обновить", false, false, [this] { plugins_.discover_plugins(); invalidate(); });
    add_btn({ px + 430.0f, py, 104.0f, 32.0f }, "Сбросить все", false, true, [this] {
        plugins_.reset_all(false);
        if (notify_) notify_("Плагины сброшены", "Все плагины отключены");
        invalidate();
    });
    add_btn({ px + 542.0f, py, 102.0f, 32.0f }, "Удалить все", false, true, [this] {
        plugins_.reset_all(true);
        if (notify_) notify_("Плагины очищены", "Все файлы плагинов удалены");
        invalidate();
    });
    py += 44.0f;

    // Plugin list
    RectF list_r{ px, py, pw, H - py - 18.0f };
    ui_draw::fill_rounded_rect(dc, list_r, 12.0f, theme_.surface_card);
    ui_draw::stroke_rounded_rect(dc, list_r, 12.0f, 1.0f, theme_.border_subtle);

    const auto& plist = plugins_.plugins();
    if (plist.empty()) {
        ui_draw::draw_text(dc, gpu_, "Плагины не найдены. Нажмите «Загрузить» или перетащите .goplugin сюда.",
                           list_r, 12.5f, theme_.text_muted, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    float card_h = 74.0f;
    int max_vis = std::max(1, static_cast<int>((list_r.h - 12.0f) / (card_h + 6.0f)));
    scroll_ = std::clamp(scroll_, 0, std::max(0, static_cast<int>(plist.size()) - max_vis));
    float cy = list_r.y + 8.0f;

    for (int i = scroll_; i < static_cast<int>(plist.size()) && (i - scroll_) < max_vis; ++i) {
        const auto& rec = plist[i];
        RectF cr{ list_r.x + 8.0f, cy, list_r.w - 16.0f, card_h };
        ui_draw::fill_rounded_rect(dc, cr, 10.0f, theme_.surface_header);
        ui_draw::stroke_rounded_rect(dc, cr, 10.0f, 1.0f, rec.status == PluginStatus::Active ? theme_.border_accent : theme_.border_subtle);

        std::string status_str = "Выключен";
        ColorF status_col = theme_.text_muted;
        if (rec.status == PluginStatus::Active) { status_str = "Активен"; status_col = theme_.success; }
        else if (rec.status == PluginStatus::Faulted) { status_str = "Ошибка"; status_col = theme_.danger_hover; }
        else if (rec.status == PluginStatus::Incompatible) { status_str = "Legacy C#"; status_col = theme_.warning; }

        ui_draw::draw_text(dc, gpu_, rec.manifest.name + "  v" + rec.manifest.version + "  [" + rec.manifest.kind + "]",
                           { cr.x + 12.0f, cr.y + 8.0f, cr.w - 210.0f, 20.0f }, 13.0f, theme_.text_primary, FontStyleKey::SemiBold);
        std::string sub = !rec.error_message.empty() ? rec.error_message : (rec.manifest.description.empty() ? rec.manifest.id : rec.manifest.description);
        ui_draw::draw_text(dc, gpu_, sub, { cr.x + 12.0f, cr.y + 30.0f, cr.w - 210.0f, 36.0f }, 11.5f,
                           rec.error_message.empty() ? theme_.text_secondary : theme_.warning, FontStyleKey::Regular,
                           DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

        ui_draw::draw_text(dc, gpu_, status_str, { cr.right() - 196.0f, cr.y + 8.0f, 70.0f, 20.0f }, 11.0f, status_col, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_TRAILING);

        std::string pid = rec.manifest.id;
        add_btn({ cr.right() - 120.0f, cr.y + 20.0f, 26.0f, 30.0f }, "↑", false, false, [this, pid] { plugins_.move_priority(pid, -1); invalidate(); });
        add_btn({ cr.right() - 90.0f, cr.y + 20.0f, 26.0f, 30.0f }, "↓", false, false, [this, pid] { plugins_.move_priority(pid, 1); invalidate(); });

        bool is_active = rec.status == PluginStatus::Active;
        add_btn({ cr.right() - 60.0f, cr.y + 20.0f, 52.0f, 30.0f }, is_active ? "Выкл" : "Вкл", is_active, false, [this, pid, is_active] {
            if (is_active) {
                plugins_.disable_plugin(pid);
            } else {
                std::string err;
                if (!plugins_.enable_plugin(pid, &err) && notify_) notify_("Ошибка плагина", err);
            }
            invalidate();
        });

        cy += card_h + 6.0f;
    }
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

LRESULT PluginManagerPopup::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_DROPFILES: {
            handled = true;
            HDROP drop = reinterpret_cast<HDROP>(wparam);
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                wchar_t path[MAX_PATH]{};
                if (DragQueryFileW(drop, i, path, MAX_PATH) > 0) {
                    std::string msg_out;
                    plugins_.install_archive_or_folder(path, msg_out);
                    if (notify_) notify_("Плагин", msg_out);
                }
            }
            DragFinish(drop);
            invalidate();
            return 0;
        }
        case WM_MOUSEMOVE: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            invalidate();
            return 0;
        }
        case WM_LBUTTONDOWN: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            auto copy = clicks_;
            for (const auto& c : copy) {
                if (c.r.contains(mouse_dip_.x, mouse_dip_.y)) {
                    if (c.fn) c.fn();
                    return 0;
                }
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            handled = true;
            int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            scroll_ = std::max(0, scroll_ + (delta > 0 ? -1 : 1));
            invalidate();
            return 0;
        }
        case WM_KEYDOWN: {
            if (wparam == VK_ESCAPE) {
                handled = true;
                close_dialog();
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

// ============================================================================
// BoardNamePopup
// ============================================================================
BoardNamePopup::BoardNamePopup(GpuContext& gpu, const ThemePalette& theme)
    : DCompWindow(gpu), theme_(theme) {}

BoardNamePopup::~BoardNamePopup() {
    if (hwnd_) KillTimer(hwnd_, kCaretTimerId);
}

bool BoardNamePopup::create(HINSTANCE hinst) {
    return create_window(hinst, L"OvergridNativeBoardName", L"Имя доски",
                         WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST, 0, 0, 360, 154);
}

void BoardNamePopup::open(const MonitorInfo& mon, const std::string& title, const std::string& initial_value,
                          std::function<void(std::optional<std::string>)> on_done) {
    title_ = title;
    on_done_ = std::move(on_done);

    text_ = utf8_to_wide(initial_value);
    if (text_.size() > kMaxNameLength) text_.resize(kMaxNameLength);
    caret_ = text_.size();
    sel_anchor_ = 0;
    scroll_x_ = 0.0f;
    focused_ = true;
    dragging_text_ = false;
    reset_caret_blink();

    float w_dip = 360.0f, h_dip = 154.0f;
    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));
    int px = mon.bounds.left + ((mon.bounds.right - mon.bounds.left) - pw) / 2;
    int py = mon.bounds.top + ((mon.bounds.bottom - mon.bounds.top) - ph) / 2;

    set_bounds(px, py, pw, ph, mon.dpi_scale, HWND_TOPMOST);
    input_rect_ = { 18.0f, 52.0f, w_dip - 36.0f, 34.0f };
    anim_active_ = true;
    anim_start_ = now_seconds();
    anim_t_ = 0.0f;
    show(true);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    SetTimer(hwnd_, kCaretTimerId, 530, nullptr);
    invalidate();
}

bool BoardNamePopup::tick(double now_sec) {
    if (!anim_active_) return false;
    float t = static_cast<float>((now_sec - anim_start_) / 0.22);
    if (t >= 1.0f) { anim_active_ = false; anim_t_ = 1.0f; }
    else { anim_t_ = ease_out_quint(t); }
    invalidate();
    return anim_active_;
}

void BoardNamePopup::close_dialog(bool emit_cancel) {
    if (!is_visible()) return;
    KillTimer(hwnd_, kCaretTimerId);
    dragging_text_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    hide();
    release_gpu_resources();
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    if (emit_cancel && cb) cb(std::nullopt);
}

void BoardNamePopup::confirm() {
    KillTimer(hwnd_, kCaretTimerId);
    dragging_text_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    std::string val = wide_to_utf8(text_);
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    hide();
    release_gpu_resources();
    if (cb) cb(val);
}

void BoardNamePopup::delete_selection() {
    if (!has_selection()) return;
    size_t s0 = std::min(caret_, sel_anchor_);
    size_t s1 = std::max(caret_, sel_anchor_);
    text_.erase(s0, s1 - s0);
    caret_ = s0;
    sel_anchor_ = s0;
}

void BoardNamePopup::copy_to_clipboard() const {
    if (!has_selection() || !OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    size_t s0 = std::min(caret_, sel_anchor_);
    size_t s1 = std::max(caret_, sel_anchor_);
    std::wstring sub = text_.substr(s0, s1 - s0);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (sub.size() + 1) * sizeof(wchar_t));
    if (mem) {
        if (auto* dst = static_cast<wchar_t*>(GlobalLock(mem))) {
            memcpy(dst, sub.c_str(), (sub.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void BoardNamePopup::paste_from_clipboard() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(hwnd_)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        if (const auto* src = static_cast<const wchar_t*>(GlobalLock(h))) {
            std::wstring cleaned;
            for (const wchar_t* p = src; *p; ++p) {
                if (*p == L'\r' || *p == L'\n') break;
                if (*p >= 32 && *p != 0x7F) cleaned.push_back(*p);
            }
            GlobalUnlock(h);
            if (!cleaned.empty()) {
                delete_selection();
                size_t avail = text_.size() < kMaxNameLength ? (kMaxNameLength - text_.size()) : 0;
                if (cleaned.size() > avail) cleaned.resize(avail);
                if (!cleaned.empty()) {
                    text_.insert(caret_, cleaned);
                    caret_ += cleaned.size();
                    sel_anchor_ = caret_;
                }
            }
        }
    }
    CloseClipboard();
}

ComPtr<IDWriteTextLayout> BoardNamePopup::build_text_layout() const {
    auto* dw = gpu_.dwrite_factory();
    auto* fmt = gpu_.text_format(13.5f, FontStyleKey::Regular,
                                 DWRITE_TEXT_ALIGNMENT_LEADING,
                                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
    if (!dw || !fmt) return nullptr;
    ComPtr<IDWriteTextLayout> layout;
    float h = input_rect_.h > 4.0f ? input_rect_.h : 34.0f;
    if (FAILED(dw->CreateTextLayout(text_.c_str(), static_cast<UINT32>(text_.size()),
                                    fmt, 4096.0f, h, &layout))) {
        return nullptr;
    }
    return layout;
}

size_t BoardNamePopup::hit_test_text_pos(float dip_x) const {
    auto layout = build_text_layout();
    if (!layout) return text_.size();
    float local_x = (dip_x - (input_rect_.x + 10.0f)) + scroll_x_;
    float local_y = input_rect_.h * 0.5f;
    BOOL is_trailing = FALSE, is_inside = FALSE;
    DWRITE_HIT_TEST_METRICS m{};
    if (FAILED(layout->HitTestPoint(local_x, local_y, &is_trailing, &is_inside, &m))) {
        return text_.size();
    }
    size_t pos = static_cast<size_t>(m.textPosition) + (is_trailing ? static_cast<size_t>(m.length) : 0);
    return std::min(pos, text_.size());
}

void BoardNamePopup::ensure_caret_visible(IDWriteTextLayout* layout, float view_w) {
    if (!layout || view_w <= 4.0f) return;
    float cx = 0.0f, cy = 0.0f;
    DWRITE_HIT_TEST_METRICS m{};
    if (FAILED(layout->HitTestTextPosition(static_cast<UINT32>(caret_), FALSE, &cx, &cy, &m))) return;
    if (cx < scroll_x_) {
        scroll_x_ = std::max(0.0f, cx - 8.0f);
    } else if (cx > scroll_x_ + view_w - 4.0f) {
        scroll_x_ = cx - (view_w - 8.0f);
    }
    if (text_.empty()) scroll_x_ = 0.0f;
}

void BoardNamePopup::reset_caret_blink() {
    caret_blink_start_ = now_seconds();
}

void BoardNamePopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    float sc = lerp(0.95f, 1.0f, anim_t_);
    float dy = lerp(8.0f, 0.0f, anim_t_);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));
    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t_));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t_));

    ui_draw::draw_text(dc, gpu_, title_, { 18.0f, 14.0f, W - 36.0f, 24.0f }, 14.0f, theme_.text_primary.with_alpha(anim_t_), FontStyleKey::SemiBold);

    input_rect_ = { 18.0f, 52.0f, W - 36.0f, 34.0f };
    ui_draw::fill_rounded_rect(dc, input_rect_, 9.0f, theme_.input_bg.with_alpha(theme_.input_bg.a * anim_t_));
    ColorF border = focused_ ? theme_.border_accent : theme_.border_subtle;
    ui_draw::stroke_rounded_rect(dc, input_rect_, 9.0f, focused_ ? 1.5f : 1.0f, border.with_alpha(border.a * anim_t_));

    // GPU-rendered Direct2D text field (works seamlessly inside WS_EX_NOREDIRECTIONBITMAP!)
    RectF text_clip = input_rect_.inset(10.0f, 2.0f);
    dc->PushAxisAlignedClip(text_clip.d2d(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    auto layout = build_text_layout();
    ensure_caret_visible(layout.Get(), text_clip.w);

    if (has_selection() && layout) {
        size_t s0 = std::min(caret_, sel_anchor_);
        size_t s1 = std::max(caret_, sel_anchor_);
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        DWRITE_HIT_TEST_METRICS m0{}, m1{};
        if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(s0), FALSE, &x0, &y0, &m0)) &&
            SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(s1), FALSE, &x1, &y1, &m1))) {
            RectF sel_r{ text_clip.x + x0 - scroll_x_, input_rect_.y + 6.0f,
                         std::max(2.0f, x1 - x0), input_rect_.h - 12.0f };
            ui_draw::fill_rounded_rect(dc, sel_r, 4.0f, theme_.accent_primary.with_alpha(0.45f * anim_t_));
        }
    }

    if (text_.empty()) {
        ui_draw::draw_text(dc, gpu_, "Введите название доски...", text_clip, 13.0f,
                           theme_.text_muted.with_alpha(theme_.text_muted.a * anim_t_));
    } else if (layout) {
        ComPtr<ID2D1SolidColorBrush> text_brush;
        if (SUCCEEDED(dc->CreateSolidColorBrush(theme_.text_primary.with_alpha(anim_t_).d2d(), &text_brush))) {
            dc->DrawTextLayout(D2D1::Point2F(text_clip.x - scroll_x_, input_rect_.y),
                               layout.Get(), text_brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    if (focused_ && layout) {
        bool caret_visible = (static_cast<int>(std::floor((now_seconds() - caret_blink_start_) / 0.53)) % 2) == 0;
        if (caret_visible) {
            float cx = 0.0f, cy = 0.0f;
            DWRITE_HIT_TEST_METRICS m{};
            if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(caret_), FALSE, &cx, &cy, &m))) {
                RectF caret_r{ text_clip.x + cx - scroll_x_, input_rect_.y + 7.0f, 1.5f, input_rect_.h - 14.0f };
                ui_draw::fill_rounded_rect(dc, caret_r, 0.75f, theme_.text_primary.with_alpha(anim_t_));
            }
        }
    }

    dc->PopAxisAlignedClip();

    btn_ok_ = { W - 200.0f, H - 46.0f, 92.0f, 32.0f };
    btn_cancel_ = { W - 100.0f, H - 46.0f, 82.0f, 32.0f };
    ui_draw::draw_button(dc, gpu_, theme_, btn_ok_, "Сохранить", nullptr, btn_ok_.contains(mouse_dip_.x, mouse_dip_.y), true);
    ui_draw::draw_button(dc, gpu_, theme_, btn_cancel_, "Отмена", nullptr, btn_cancel_.contains(mouse_dip_.x, mouse_dip_.y), false);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

LRESULT BoardNamePopup::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_TIMER: {
            if (wparam == kCaretTimerId) {
                handled = true;
                invalidate();
                return 0;
            }
            break;
        }
        case WM_SETFOCUS: {
            handled = true;
            focused_ = true;
            reset_caret_blink();
            invalidate();
            return 0;
        }
        case WM_KILLFOCUS: {
            handled = true;
            focused_ = false;
            invalidate();
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lparam) == HTCLIENT) {
                handled = true;
                if (input_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                } else if (btn_ok_.contains(mouse_dip_.x, mouse_dip_.y) || btn_cancel_.contains(mouse_dip_.x, mouse_dip_.y)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                } else {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                }
                return TRUE;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (dragging_text_) {
                caret_ = hit_test_text_pos(mouse_dip_.x);
                reset_caret_blink();
            }
            invalidate();
            return 0;
        }
        case WM_LBUTTONDOWN: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (btn_ok_.contains(mouse_dip_.x, mouse_dip_.y)) {
                confirm();
                return 0;
            }
            if (btn_cancel_.contains(mouse_dip_.x, mouse_dip_.y)) {
                close_dialog(true);
                return 0;
            }
            if (input_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                SetFocus(hwnd_);
                focused_ = true;
                caret_ = hit_test_text_pos(mouse_dip_.x);
                if ((GetKeyState(VK_SHIFT) & 0x8000) == 0) {
                    sel_anchor_ = caret_;
                }
                dragging_text_ = true;
                SetCapture(hwnd_);
                reset_caret_blink();
                invalidate();
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (input_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                SetFocus(hwnd_);
                focused_ = true;
                sel_anchor_ = 0;
                caret_ = text_.size();
                reset_caret_blink();
                invalidate();
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            if (dragging_text_) {
                handled = true;
                dragging_text_ = false;
                if (GetCapture() == hwnd_) ReleaseCapture();
                return 0;
            }
            break;
        }
        case WM_CHAR: {
            handled = true;
            wchar_t ch = static_cast<wchar_t>(wparam);
            if (ch >= 32 && ch != 0x7F) {
                delete_selection();
                if (text_.size() < kMaxNameLength) {
                    text_.insert(text_.begin() + static_cast<ptrdiff_t>(caret_), ch);
                    caret_++;
                    sel_anchor_ = caret_;
                }
                reset_caret_blink();
                invalidate();
            }
            return 0;
        }
        case WM_KEYDOWN: {
            handled = true;
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

            switch (wparam) {
                case VK_ESCAPE:
                    close_dialog(true);
                    return 0;
                case VK_RETURN:
                    confirm();
                    return 0;
                case VK_BACK:
                    if (has_selection()) {
                        delete_selection();
                    } else if (caret_ > 0) {
                        if (ctrl) {
                            size_t pos = caret_;
                            while (pos > 0 && text_[pos - 1] == L' ') pos--;
                            while (pos > 0 && text_[pos - 1] != L' ') pos--;
                            text_.erase(pos, caret_ - pos);
                            caret_ = pos;
                            sel_anchor_ = pos;
                        } else {
                            text_.erase(caret_ - 1, 1);
                            caret_--;
                            sel_anchor_ = caret_;
                        }
                    }
                    break;
                case VK_DELETE:
                    if (has_selection()) {
                        delete_selection();
                    } else if (caret_ < text_.size()) {
                        text_.erase(caret_, 1);
                    }
                    break;
                case VK_LEFT:
                    if (!shift && has_selection()) {
                        caret_ = std::min(caret_, sel_anchor_);
                        sel_anchor_ = caret_;
                    } else if (caret_ > 0) {
                        if (ctrl) {
                            while (caret_ > 0 && text_[caret_ - 1] == L' ') caret_--;
                            while (caret_ > 0 && text_[caret_ - 1] != L' ') caret_--;
                        } else {
                            caret_--;
                        }
                        if (!shift) sel_anchor_ = caret_;
                    }
                    break;
                case VK_RIGHT:
                    if (!shift && has_selection()) {
                        caret_ = std::max(caret_, sel_anchor_);
                        sel_anchor_ = caret_;
                    } else if (caret_ < text_.size()) {
                        if (ctrl) {
                            while (caret_ < text_.size() && text_[caret_] != L' ') caret_++;
                            while (caret_ < text_.size() && text_[caret_] == L' ') caret_++;
                        } else {
                            caret_++;
                        }
                        if (!shift) sel_anchor_ = caret_;
                    }
                    break;
                case VK_HOME:
                    caret_ = 0;
                    if (!shift) sel_anchor_ = caret_;
                    break;
                case VK_END:
                    caret_ = text_.size();
                    if (!shift) sel_anchor_ = caret_;
                    break;
                case 'A':
                    if (ctrl) {
                        sel_anchor_ = 0;
                        caret_ = text_.size();
                    }
                    break;
                case 'C':
                    if (ctrl) copy_to_clipboard();
                    break;
                case 'X':
                    if (ctrl && has_selection()) {
                        copy_to_clipboard();
                        delete_selection();
                    }
                    break;
                case 'V':
                    if (ctrl) paste_from_clipboard();
                    break;
                default:
                    handled = false;
                    return DCompWindow::handle_message(msg, wparam, lparam, handled);
            }
            reset_caret_blink();
            invalidate();
            return 0;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
