#include "ui/popups.hpp"
#include "core/config_store.hpp"
#include "core/crash_guard.hpp"
#include "core/updater.hpp"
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
    bool same_visible = is_visible() && tile_ == &tile;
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

    set_bounds(tx, ty, pw, ph, mon.dpi_scale, nullptr);
    closing_ = false;
    set_click_through(false);
    if (!same_visible) {
        anim_.snap(0.0f);
    }
    anim_.animate_to(1.0f, 24.0f, now_seconds());
    show(false);
    SetTimer(hwnd_, kHoverCheckTimer, 110, nullptr);
    invalidate();
}

void TileBubblePopup::close_bubble(bool immediate) {
    if (!is_visible()) return;
    KillTimer(hwnd_, kHoverCheckTimer);
    dragging_slider_ = false;
    if (immediate) {
        anim_.snap(0.0f);
        closing_ = false;
        set_click_through(false);
        hide();
        board_ = nullptr;
        tile_ = nullptr;
        if (cb_.on_closed) cb_.on_closed();
        return;
    }
    if (closing_) return;
    closing_ = true;
    set_click_through(true);
    anim_.animate_to(0.0f, 26.0f, now_seconds());
    if (!anim_.active) {
        closing_ = false;
        set_click_through(false);
        hide();
        board_ = nullptr;
        tile_ = nullptr;
        if (cb_.on_closed) cb_.on_closed();
        return;
    }
    invalidate();
}

bool TileBubblePopup::tick(double now_sec) {
    if (!anim_.active) return false;
    bool still = anim_.tick(now_sec);
    if (!still && closing_) {
        closing_ = false;
        set_click_through(false);
        hide();
        board_ = nullptr;
        tile_ = nullptr;
        if (cb_.on_closed) cb_.on_closed();
    }
    invalidate();
    return still;
}

bool TileBubblePopup::contains_screen_point(int sx, int sy) const {
    if (!is_visible()) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd_, &rc)) return false;
    return sx >= rc.left && sx <= rc.right && sy >= rc.top && sy <= rc.bottom;
}

void TileBubblePopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    clicks_.clear();
    float anim_t = anim_.value;
    if (!board_ || !tile_ || anim_t <= 0.01f) return;

    float sc = lerp(0.94f, 1.0f, anim_t);
    float dy = lerp(-10.0f, 0.0f, anim_t);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, 0.0f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));

    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t));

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
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            handled = true;
            if (closing_) return 0;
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
    bool was_visible = is_visible();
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

    set_bounds(px, py, pw, ph, mon.dpi_scale, nullptr);

    if (search_edit_) {
        int ex = static_cast<int>(std::lround(20.0f * dpi_scale_));
        int ey = static_cast<int>(std::lround((windows_only ? 58.0f : 154.0f) * dpi_scale_));
        int ew = static_cast<int>(std::lround((w_dip - 134.0f) * dpi_scale_));
        int eh = static_cast<int>(std::lround(26.0f * dpi_scale_));
        MoveWindow(search_edit_, ex, ey, ew, eh, TRUE);
        SetWindowTextW(search_edit_, utf8_to_wide(initial_search).c_str());
        ShowWindow(search_edit_, SW_SHOW);
    }

    refresh_windows();
    opening_ = true;
    closing_ = false;
    set_click_through(false);
    if (!was_visible) {
        anim_.snap(0.0f);
    }
    anim_.animate_to(1.0f, 24.0f, now_seconds());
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
    if (!anim_.active) return false;
    bool still = anim_.tick(now_sec);
    if (!still && closing_) {
        closing_ = false;
        set_click_through(false);
        hide();
    }
    invalidate();
    return still;
}

void TilePickerPopup::close_picker(bool emit_cancel, bool immediate) {
    if (!is_visible()) return;
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    if (search_edit_) ShowWindow(search_edit_, SW_HIDE);
    if (immediate) {
        anim_.snap(0.0f);
        closing_ = false;
        set_click_through(false);
        hide();
        if (emit_cancel && cb) cb(std::nullopt);
        return;
    }
    if (!closing_) {
        closing_ = true;
        set_click_through(true);
        anim_.animate_to(0.0f, 26.0f, now_seconds());
        if (!anim_.active) {
            closing_ = false;
            set_click_through(false);
            hide();
        } else {
            invalidate();
        }
    }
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

    float anim_t = anim_.value;
    if (anim_t <= 0.005f) return;

    float sc = lerp(0.95f, 1.0f, anim_t);
    float dy = lerp(10.0f, 0.0f, anim_t);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));

    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t));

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
            auto cb = std::move(on_done_); on_done_ = nullptr; close_picker(false, false);
            if (cb) cb(Result{ TileKind::MediaWidget });
        });
        widget_btn("Заметки", &in, [this] {
            auto cb = std::move(on_done_); on_done_ = nullptr; close_picker(false, false);
            if (cb) cb(Result{ TileKind::NotesWidget });
        });
        widget_btn("Таймер", &it, [this] {
            auto cb = std::move(on_done_); on_done_ = nullptr; close_picker(false, false);
            if (cb) cb(Result{ TileKind::TimerWidget });
        });

        for (const auto& pw_item : plugins_.widgets()) {
            const bool is_discord_widget =
                (pw_item.plugin_id == "overgrid.discord" || pw_item.icon_utf8 == "discord");
            float btn_w = is_discord_widget ? 142.0f : 114.0f;
            if (wx + btn_w > px + pw) {
                btn_w = (px + pw) - wx;
                if (btn_w < 104.0f) break;
            }
            auto captured = pw_item;
            RectF r{ wx, py, btn_w, 44.0f };
            bool hov = r.contains(mouse_dip_.x, mouse_dip_.y);

            if (is_discord_widget) {
                // Element #6 Variant B: Branded Badge — "Discord Голос" (Milanote Charcoal + harmonized #5865F2)
                ColorF bg = hov ? theme_.control_hover : theme_.control_idle;
                ColorF brd{};
                ColorF::parse_hex(hov ? "#B35865F2" : "#735865F2", brd);
                ColorF badge_bg{};
                ColorF::parse_hex("#385865F2", badge_bg);
                ColorF badge_fg{};
                ColorF::parse_hex("#FF818CF8", badge_fg);

                ui_draw::fill_rounded_rect(dc, r, 10.0f, bg);
                ui_draw::stroke_rounded_rect(dc, r, 10.0f, 1.0f, brd);

                // Left 26x26 branded icon tile
                RectF ib{ r.x + 9.0f, r.y + (r.h - 26.0f) * 0.5f, 26.0f, 26.0f };
                ui_draw::fill_rounded_rect(dc, ib, 7.0f, badge_bg);

                // Crisp vector Discord Clyde mark inside badge
                float cx = ib.x + ib.w * 0.5f;
                float cy = ib.y + ib.h * 0.5f;
                float s = 15.0f;
                ui_draw::fill_rounded_rect(dc, { cx - s * 0.44f, cy - s * 0.30f, s * 0.88f, s * 0.60f }, s * 0.22f, badge_fg);
                ui_draw::fill_circle(dc, { cx - s * 0.16f, cy + s * 0.01f }, s * 0.105f, theme_.control_idle);
                ui_draw::fill_circle(dc, { cx + s * 0.16f, cy + s * 0.01f }, s * 0.105f, theme_.control_idle);

                // Right two-line typography: "Discord" + "Голос"
                float tx = ib.right() + 8.0f;
                float tw = std::max(10.0f, r.right() - tx - 8.0f);
                ui_draw::draw_text(dc, gpu_, "Discord", { tx, r.y + 6.0f, tw, 17.0f }, 11.5f,
                                   theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_LEADING);
                ui_draw::draw_text(dc, gpu_, "Голос", { tx, r.y + 22.0f, tw, 15.0f }, 9.8f,
                                   theme_.text_secondary, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else {
                ui_draw::draw_button(dc, gpu_, theme_, r, pw_item.display_name, nullptr, hov, false, false, 10.0f, 12.0f);
            }

            clicks_.push_back({ r, [this, captured] {
                auto cb = std::move(on_done_); on_done_ = nullptr; close_picker(false, false);
                if (cb) {
                    Result res;
                    res.kind = TileKind::PluginWidget;
                    res.plugin_widget_type_id = captured.full_type_id;
                    res.plugin_widget_name = captured.display_name;
                    res.plugin_default_w = captured.default_width;
                    res.plugin_default_h = captured.default_height;
                    cb(std::move(res));
                }
            }});
            wx += btn_w + 8.0f;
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
            auto cb = std::move(on_done_); on_done_ = nullptr; close_picker(false, false);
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
            if (closing_) return 0;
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
            if (closing_) return 0;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            for (const auto& [rr, idx] : row_rects_) {
                if (rr.contains(mouse_dip_.x, mouse_dip_.y) && idx < static_cast<int>(filtered_.size())) {
                    auto win = filtered_[idx];
                    auto cb = std::move(on_done_); on_done_ = nullptr; close_picker(false, false);
                    if (cb) cb(Result{ TileKind::Window, win });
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
        case WM_MOUSEWHEEL: {
            handled = true;
            int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            scroll_offset_ = std::max(0, scroll_offset_ + (delta > 0 ? -1 : 1));
            invalidate();
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wparam) == WA_INACTIVE && !opening_ && is_open()) {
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
// PluginManagerPopup (Installed Manager + Open-Network Plugin Browser)
// ============================================================================
PluginManagerPopup::PluginManagerPopup(GpuContext& gpu, const ThemePalette& theme, OverlayConfig& cfg,
                                       PluginManager& plugins, PluginStore& store)
    : DCompWindow(gpu), theme_(theme), cfg_(cfg), plugins_(plugins), store_(store) {}

bool PluginManagerPopup::create(HINSTANCE hinst) {
    bool ok = create_window(hinst, L"OvergridNativePluginMgr", L"Менеджер и браузер плагинов",
                            WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_ACCEPTFILES, 0, 0, 760, 560);
    if (ok) DragAcceptFiles(hwnd_, TRUE);
    return ok;
}

void PluginManagerPopup::open(const MonitorInfo& mon, Callbacks cb, Tab initial_tab,
                              const std::string& initial_search) {
    bool was_visible = is_visible();
    cb_ = std::move(cb);
    active_tab_ = initial_tab;
    search_focused_ = false;
    pending_consent_id_.clear();
    if (!initial_search.empty()) {
        search_text_ = utf8_to_wide(initial_search);
        catalog_scroll_ = 0;
    }
    plugins_.discover_plugins();

    float w_dip = 760.0f, h_dip = 560.0f;
    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));
    int px = mon.bounds.left + ((mon.bounds.right - mon.bounds.left) - pw) / 2;
    int py = mon.bounds.top + ((mon.bounds.bottom - mon.bounds.top) - ph) / 2;

    set_bounds(px, py, pw, ph, mon.dpi_scale, nullptr);
    closing_ = false;
    set_click_through(false);
    if (!was_visible) {
        anim_.snap(0.0f);
    }
    anim_.animate_to(1.0f, 24.0f, now_seconds());
    show(true);
    SetForegroundWindow(hwnd_);
    invalidate();

    if (active_tab_ == Tab::Catalog && cb_.on_refresh_catalog) {
        cb_.on_refresh_catalog(false);
    }
}

void PluginManagerPopup::set_tab(Tab tab) {
    if (active_tab_ == tab) return;
    active_tab_ = tab;
    search_focused_ = false;
    pending_consent_id_.clear();
    if (tab == Tab::Catalog && cb_.on_refresh_catalog) {
        cb_.on_refresh_catalog(false);
    }
    invalidate();
}

bool PluginManagerPopup::tick(double now_sec) {
    if (!anim_.active) return false;
    bool still = anim_.tick(now_sec);
    if (!still && closing_) {
        closing_ = false;
        set_click_through(false);
        hide();
        release_gpu_resources();
        if (cb_.on_closed) cb_.on_closed();
    }
    invalidate();
    return still;
}

void PluginManagerPopup::close_dialog(bool immediate) {
    if (!is_visible()) return;
    search_focused_ = false;
    if (immediate) {
        anim_.snap(0.0f);
        closing_ = false;
        set_click_through(false);
        hide();
        release_gpu_resources();
        if (cb_.on_closed) cb_.on_closed();
        return;
    }
    if (closing_) return;
    closing_ = true;
    set_click_through(true);
    anim_.animate_to(0.0f, 26.0f, now_seconds());
    if (!anim_.active) {
        closing_ = false;
        set_click_through(false);
        hide();
        release_gpu_resources();
        if (cb_.on_closed) cb_.on_closed();
        return;
    }
    invalidate();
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
        if (cb_.notify) cb_.notify("Установка плагина", msg);
        invalidate();
    }
}

void PluginManagerPopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    clicks_.clear();
    search_rect_ = {};

    float anim_t = anim_.value;
    if (anim_t <= 0.005f) return;

    float sc = lerp(0.95f, 1.0f, anim_t);
    float dy = lerp(10.0f, 0.0f, anim_t);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));
    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 18.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t));

    float px = 18.0f, py = 14.0f, pw = W - 36.0f;

    // Header: Title + Segmented Tabs + Close
    ui_draw::draw_text(dc, gpu_, "Плагины Overgrid",
                       { px, py, 190.0f, 28.0f }, 15.0f, theme_.text_primary, FontStyleKey::SemiBold);

    auto updates = store_.available_updates_snapshot();
    auto catalog = store_.catalog_snapshot();

    std::string inst_lbl = "Установленные (" + std::to_string(plugins_.plugins().size()) + ")";
    if (!updates.empty()) inst_lbl += " • " + std::to_string(updates.size()) + "↑";
    std::string cat_lbl = "Каталог сети (" + std::to_string(catalog.size()) + ")";

    float tab_x = px + 186.0f;
    RectF t_inst{ tab_x, py - 1.0f, 192.0f, 30.0f };
    RectF t_cat{ tab_x + 200.0f, py - 1.0f, 184.0f, 30.0f };
    ui_draw::draw_button(dc, gpu_, theme_, t_inst, inst_lbl, nullptr,
                         t_inst.contains(mouse_dip_.x, mouse_dip_.y), active_tab_ == Tab::Installed, false, 9.0f, 12.0f);
    clicks_.push_back({ t_inst, [this] { set_tab(Tab::Installed); } });

    ui_draw::draw_button(dc, gpu_, theme_, t_cat, cat_lbl, nullptr,
                         t_cat.contains(mouse_dip_.x, mouse_dip_.y), active_tab_ == Tab::Catalog, false, 9.0f, 12.0f);
    clicks_.push_back({ t_cat, [this] { set_tab(Tab::Catalog); } });

    ui_draw::IconId i_close = ui_draw::IconId::Close;
    RectF b_close{ W - 44.0f, 12.0f, 28.0f, 28.0f };
    ui_draw::draw_button(dc, gpu_, theme_, b_close, "", &i_close, b_close.contains(mouse_dip_.x, mouse_dip_.y), false, true, 8.0f);
    clicks_.push_back({ b_close, [this] { close_dialog(); } });
    py += 40.0f;

    if (active_tab_ == Tab::Installed) {
        render_installed_tab(dc, px, py, pw, H);
    } else {
        render_catalog_tab(dc, px, py, pw, H);
    }

    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

void PluginManagerPopup::render_installed_tab(ID2D1DeviceContext* dc, float px, float py, float pw, float H) {
    auto add_btn = [&](RectF r, std::string_view label, bool active, bool danger, std::function<void()> fn) {
        ui_draw::draw_button(dc, gpu_, theme_, r, label, nullptr, r.contains(mouse_dip_.x, mouse_dip_.y), active, danger, 9.0f, 11.5f);
        clicks_.push_back({ r, std::move(fn) });
    };

    auto updates = store_.available_updates_snapshot();

    // Toolbar
    float tx = px;
    add_btn({ tx, py, 148.0f, 30.0f }, "Из файла (.goplugin)", true, false, [this] { browse_and_install(); });
    tx += 154.0f;
    if (!updates.empty()) {
        std::string upd_all = "Обновить все (" + std::to_string(updates.size()) + ")";
        add_btn({ tx, py, 140.0f, 30.0f }, upd_all, true, false, [this, updates] {
            for (const auto& [_, ent] : updates) {
                if (cb_.on_install_entry) cb_.on_install_entry(ent);
            }
        });
        tx += 146.0f;
    } else {
        add_btn({ tx, py, 134.0f, 30.0f }, "Проверить апдейты", false, false, [this] {
            if (cb_.on_check_updates) cb_.on_check_updates(true);
        });
        tx += 140.0f;
    }
    add_btn({ tx, py, 152.0f, 30.0f }, cfg_.plugins.auto_update_plugins ? "Автоапдейт: ВКЛ" : "Автоапдейт: ВЫКЛ",
            cfg_.plugins.auto_update_plugins, false, [this] {
        if (cb_.on_toggle_auto_update) cb_.on_toggle_auto_update(!cfg_.plugins.auto_update_plugins);
        invalidate();
    });
    tx += 158.0f;
    add_btn({ tx, py, 78.0f, 30.0f }, "Папка", false, false, [this] {
        ShellExecuteW(nullptr, L"open", ConfigStore::plugins_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
    tx += 84.0f;
    add_btn({ tx, py, 86.0f, 30.0f }, "Сбросить", false, true, [this] {
        plugins_.reset_all(false);
        if (cb_.notify) cb_.notify("Плагины сброшены", "Все плагины отключены");
        invalidate();
    });
    tx += 92.0f;
    add_btn({ tx, py, pw - (tx - px), 30.0f }, "Очистить", false, true, [this] {
        plugins_.reset_all(true);
        if (cb_.notify) cb_.notify("Плагины удалены", "Все файлы плагинов удалены");
        invalidate();
    });
    py += 40.0f;

    // Installed list container
    RectF list_r{ px, py, pw, H - py - 18.0f };
    ui_draw::fill_rounded_rect(dc, list_r, 12.0f, theme_.surface_card);
    ui_draw::stroke_rounded_rect(dc, list_r, 12.0f, 1.0f, theme_.border_subtle);

    const auto& plist = plugins_.plugins();
    if (plist.empty()) {
        ui_draw::draw_text(dc, gpu_,
            "Плагины ещё не установлены.\nПерейдите во вкладку «Каталог сети» или перетащите файл .goplugin сюда.",
            list_r.inset(24.0f, 24.0f), 12.5f, theme_.text_muted, FontStyleKey::Regular,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        return;
    }

    float card_h = 78.0f;
    int max_vis = std::max(1, static_cast<int>((list_r.h - 12.0f) / (card_h + 6.0f)));
    installed_scroll_ = std::clamp(installed_scroll_, 0, std::max(0, static_cast<int>(plist.size()) - max_vis));
    float cy = list_r.y + 8.0f;

    for (int i = installed_scroll_; i < static_cast<int>(plist.size()) && (i - installed_scroll_) < max_vis; ++i) {
        const auto& rec = plist[i];
        RectF cr{ list_r.x + 8.0f, cy, list_r.w - 16.0f, card_h };
        ui_draw::fill_rounded_rect(dc, cr, 10.0f, theme_.surface_header);
        ColorF brd = rec.status == PluginStatus::Active ? theme_.border_accent : theme_.border_subtle;
        ui_draw::stroke_rounded_rect(dc, cr, 10.0f, 1.0f, brd);

        std::string status_str = "Выключен";
        ColorF status_col = theme_.text_muted;
        if (rec.pending_restart_update) { status_str = "Перезапуск"; status_col = theme_.accent_glow; }
        else if (rec.status == PluginStatus::Active) { status_str = "Активен"; status_col = theme_.success; }
        else if (rec.status == PluginStatus::Faulted) { status_str = "Ошибка"; status_col = theme_.danger_hover; }
        else if (rec.status == PluginStatus::Incompatible) { status_str = "Несовм."; status_col = theme_.warning; }

        auto upd_it = updates.find(rec.manifest.id);
        bool has_update = (upd_it != updates.end());
        auto dl_prog = store_.active_download_progress(rec.manifest.id);

        float controls_w = (has_update || dl_prog) ? 290.0f : 210.0f;
        std::string hdr = rec.manifest.name + "  v" + rec.manifest.version + "  [" + rec.manifest.kind + "]";
        if (!rec.manifest.author.empty() && rec.manifest.author != "Unknown") {
            hdr += "  • " + rec.manifest.author;
        }
        ui_draw::draw_text(dc, gpu_, hdr,
                           { cr.x + 12.0f, cr.y + 8.0f, cr.w - controls_w - 20.0f, 20.0f },
                           13.0f, theme_.text_primary, FontStyleKey::SemiBold);

        std::string sub = !rec.error_message.empty()
            ? rec.error_message
            : (rec.manifest.description.empty() ? rec.manifest.id : rec.manifest.description);
        ui_draw::draw_text(dc, gpu_, sub,
                           { cr.x + 12.0f, cr.y + 30.0f, cr.w - controls_w - 20.0f, 40.0f },
                           11.5f, rec.error_message.empty() ? theme_.text_secondary : theme_.warning,
                           FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

        // Status label
        ui_draw::draw_text(dc, gpu_, status_str,
                           { cr.right() - controls_w, cr.y + 7.0f, controls_w - 12.0f, 18.0f },
                           11.0f, status_col, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_TRAILING);

        // Action buttons row
        float rx = cr.right() - 10.0f;
        float by = cr.y + 32.0f;
        std::string pid = rec.manifest.id;

        // Uninstall button
        RectF b_del{ rx - 28.0f, by, 28.0f, 30.0f };
        ui_draw::IconId i_tr = ui_draw::IconId::Trash;
        ui_draw::draw_button(dc, gpu_, theme_, b_del, "", &i_tr, b_del.contains(mouse_dip_.x, mouse_dip_.y), false, true, 8.0f);
        clicks_.push_back({ b_del, [this, pid] {
            bool def = false;
            std::string msg;
            plugins_.uninstall_plugin(pid, def, msg);
            if (cb_.notify) cb_.notify("Удаление плагина", msg);
            invalidate();
        } });
        rx -= 34.0f;

        // Enable / Disable button
        bool is_active = rec.status == PluginStatus::Active;
        RectF b_tog{ rx - 56.0f, by, 56.0f, 30.0f };
        add_btn(b_tog, is_active ? "Выкл" : "Вкл", is_active, false, [this, pid, is_active] {
            if (is_active) {
                plugins_.disable_plugin(pid);
            } else {
                std::string err;
                if (!plugins_.enable_plugin(pid, &err) && cb_.notify) cb_.notify("Ошибка плагина", err);
            }
            invalidate();
        });
        rx -= 62.0f;

        // Priority ↓ / ↑
        add_btn({ rx - 26.0f, by, 26.0f, 30.0f }, "↓", false, false, [this, pid] { plugins_.move_priority(pid, 1); invalidate(); });
        rx -= 30.0f;
        add_btn({ rx - 26.0f, by, 26.0f, 30.0f }, "↑", false, false, [this, pid] { plugins_.move_priority(pid, -1); invalidate(); });
        rx -= 34.0f;

        // Download progress or Update button
        if (dl_prog) {
            RectF pr{ rx - 104.0f, by + 4.0f, 104.0f, 22.0f };
            ui_draw::fill_rounded_rect(dc, pr, 7.0f, theme_.control_idle);
            ui_draw::fill_rounded_rect(dc, { pr.x, pr.y, pr.w * (*dl_prog), pr.h }, 7.0f, theme_.accent_primary);
            std::string pct = std::to_string(static_cast<int>(std::lround(*dl_prog * 100.0f))) + "%";
            ui_draw::draw_text(dc, gpu_, pct, pr, 11.0f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (has_update) {
            auto upd_ent = upd_it->second;
            std::string ulbl = "↑ v" + upd_ent.version;
            add_btn({ rx - 104.0f, by, 104.0f, 30.0f }, ulbl, true, false, [this, upd_ent] {
                if (cb_.on_install_entry) cb_.on_install_entry(upd_ent);
            });
        }

        cy += card_h + 6.0f;
    }
}

void PluginManagerPopup::render_catalog_tab(ID2D1DeviceContext* dc, float px, float py, float pw, float H) {
    auto add_btn = [&](RectF r, std::string_view label, bool active, bool danger, std::function<void()> fn) {
        ui_draw::draw_button(dc, gpu_, theme_, r, label, nullptr, r.contains(mouse_dip_.x, mouse_dip_.y), active, danger, 9.0f, 11.5f);
        clicks_.push_back({ r, std::move(fn) });
    };

    // Row 1: Search bar + Install by URL/GitHub + Refresh
    float right_btns_w = 246.0f;
    search_rect_ = { px, py, pw - right_btns_w - 8.0f, 32.0f };
    bool s_hov = search_rect_.contains(mouse_dip_.x, mouse_dip_.y);
    ui_draw::fill_rounded_rect(dc, search_rect_, 9.0f, theme_.input_bg);
    ColorF s_brd = search_focused_ ? theme_.border_accent : (s_hov ? theme_.border_accent.with_alpha(0.5f) : theme_.border_subtle);
    ui_draw::stroke_rounded_rect(dc, search_rect_, 9.0f, search_focused_ ? 1.4f : 1.0f, s_brd);

    ui_draw::draw_icon(dc, ui_draw::IconId::Search, { search_rect_.x + 10.0f, search_rect_.y + 9.0f, 14.0f, 14.0f }, theme_.text_muted, 1.6f);
    RectF txt_r{ search_rect_.x + 30.0f, search_rect_.y, search_rect_.w - (search_text_.empty() ? 38.0f : 62.0f), 32.0f };
    if (search_text_.empty()) {
        ui_draw::draw_text(dc, gpu_, search_focused_ ? "|" : "Поиск по названию, тегу, автору...", txt_r, 12.0f,
                           search_focused_ ? theme_.text_primary : theme_.text_muted);
    } else {
        std::string q = wide_to_utf8(search_text_);
        if (search_focused_) q += "|";
        ui_draw::draw_text(dc, gpu_, q, txt_r, 12.0f, theme_.text_primary);

        RectF clr_r{ search_rect_.right() - 26.0f, search_rect_.y + 4.0f, 22.0f, 24.0f };
        ui_draw::draw_icon(dc, ui_draw::IconId::Close, clr_r.inset(5.0f, 6.0f),
                           clr_r.contains(mouse_dip_.x, mouse_dip_.y) ? theme_.text_primary : theme_.text_muted, 1.5f);
        clicks_.push_back({ clr_r, [this] {
            search_text_.clear();
            catalog_scroll_ = 0;
            invalidate();
        } });
    }

    float bx = search_rect_.right() + 8.0f;
    add_btn({ bx, py, 144.0f, 32.0f }, "+ GitHub / URL", true, false, [this] {
        if (cb_.on_prompt_install_source) cb_.on_prompt_install_source();
    });
    add_btn({ bx + 150.0f, py, 96.0f, 32.0f }, store_.is_refreshing_catalog() ? "Загрузка..." : "Обновить",
            false, false, [this] {
        if (cb_.on_refresh_catalog) cb_.on_refresh_catalog(true);
    });
    py += 40.0f;

    // Row 2: Category pills + status indicator
    struct CatDef { const char* id; const char* label; float w; };
    static constexpr CatDef kCats[] = {
        { "",             "Все",         50.0f },
        { "media",        "Медиа",       64.0f },
        { "widgets",      "Виджеты",     74.0f },
        { "themes",       "Темы",        58.0f },
        { "utilities",    "Утилиты",     74.0f },
        { "integrations", "Интеграции",  88.0f }
    };
    float cx = px;
    for (const auto& cat : kCats) {
        bool act = (active_category_ == cat.id);
        std::string cid = cat.id;
        add_btn({ cx, py, cat.w, 26.0f }, cat.label, act, false, [this, cid] {
            active_category_ = cid;
            catalog_scroll_ = 0;
            invalidate();
        });
        cx += cat.w + 6.0f;
    }

    std::string st_txt = store_.is_refreshing_catalog()
        ? "Синхронизация реестров..."
        : (store_.is_catalog_offline() ? "Оффлайн (кэш)" : store_.last_status_message());
    ColorF st_col = store_.is_catalog_offline() ? theme_.warning : theme_.text_muted;
    ui_draw::draw_text(dc, gpu_, st_txt, { cx + 4.0f, py, pw - (cx - px) - 4.0f, 26.0f },
                       11.0f, st_col, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_TRAILING);
    py += 34.0f;

    // Filter catalog entries
    auto all_entries = store_.catalog_snapshot();
    std::string q_utf8 = wide_to_utf8(search_text_);
    std::vector<PluginCatalogEntry> filtered;
    filtered.reserve(all_entries.size());
    for (const auto& e : all_entries) {
        if (!active_category_.empty() && e.category != active_category_) continue;
        if (!q_utf8.empty()) {
            bool match = icontains_utf8(e.name, q_utf8) ||
                         icontains_utf8(e.id, q_utf8) ||
                         icontains_utf8(e.description, q_utf8) ||
                         icontains_utf8(e.author, q_utf8);
            if (!match) {
                for (const auto& t : e.tags) {
                    if (icontains_utf8(t, q_utf8)) { match = true; break; }
                }
            }
            if (!match) continue;
        }
        filtered.push_back(e);
    }

    // Catalog list container (leave 44 DIP at bottom for footer)
    float footer_h = 38.0f;
    RectF list_r{ px, py, pw, std::max(80.0f, H - py - footer_h - 14.0f) };
    ui_draw::fill_rounded_rect(dc, list_r, 12.0f, theme_.surface_card);
    ui_draw::stroke_rounded_rect(dc, list_r, 12.0f, 1.0f, theme_.border_subtle);

    if (filtered.empty()) {
        std::string empty_msg = all_entries.empty()
            ? (store_.is_refreshing_catalog()
                ? "Загрузка открытого каталога плагинов..."
                : "Каталог пуст. Нажмите «Обновить» или установите плагин по ссылке «+ GitHub / URL».")
            : "По вашему запросу ничего не найдено.";
        ui_draw::draw_text(dc, gpu_, empty_msg, list_r.inset(24.0f, 24.0f), 12.5f, theme_.text_muted,
                           FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else {
        float card_h = 84.0f;
        int max_vis = std::max(1, static_cast<int>((list_r.h - 12.0f) / (card_h + 6.0f)));
        catalog_scroll_ = std::clamp(catalog_scroll_, 0, std::max(0, static_cast<int>(filtered.size()) - max_vis));
        float cy = list_r.y + 8.0f;

        for (int i = catalog_scroll_; i < static_cast<int>(filtered.size()) && (i - catalog_scroll_) < max_vis; ++i) {
            const auto& e = filtered[i];
            RectF cr{ list_r.x + 8.0f, cy, list_r.w - 16.0f, card_h };
            ui_draw::fill_rounded_rect(dc, cr, 10.0f, theme_.surface_header);

            const auto* inst = plugins_.find_plugin(e.id);
            bool has_upd = inst && !e.version.empty() && is_newer_version(e.version, inst->manifest.version);
            ui_draw::stroke_rounded_rect(dc, cr, 10.0f, 1.0f, has_upd ? theme_.border_accent : theme_.border_subtle);

            // Title + version + trust pill + author
            std::string trust_badge = "Сообщество";
            ColorF trust_col = theme_.text_muted;
            if (e.trust == PluginTrustLevel::Official) { trust_badge = "★ Официальный"; trust_col = theme_.accent_glow; }
            else if (e.trust == PluginTrustLevel::Verified) { trust_badge = "✓ Проверен"; trust_col = theme_.success; }

            std::string title_line = e.name + "  v" + e.version + "  • " + e.author;
            ui_draw::draw_text(dc, gpu_, title_line, { cr.x + 12.0f, cr.y + 8.0f, cr.w - 255.0f, 20.0f },
                               13.0f, theme_.text_primary, FontStyleKey::SemiBold);
            ui_draw::draw_text(dc, gpu_, trust_badge, { cr.right() - 242.0f, cr.y + 9.0f, 112.0f, 18.0f },
                               11.0f, trust_col, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_TRAILING);

            // Description
            ui_draw::draw_text(dc, gpu_, e.description.empty() ? e.id : e.description,
                               { cr.x + 12.0f, cr.y + 29.0f, cr.w - 150.0f, 32.0f },
                               11.5f, theme_.text_secondary, FontStyleKey::Regular,
                               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

            // Bottom meta line: permissions / kind / tags
            std::string meta_line = "[" + e.kind + "]";
            if (!e.permissions.empty()) {
                meta_line += "  Права: ";
                for (size_t k = 0; k < e.permissions.size(); ++k) {
                    if (k > 0) meta_line += ", ";
                    meta_line += e.permissions[k];
                }
            }
            ui_draw::draw_text(dc, gpu_, meta_line, { cr.x + 12.0f, cr.bottom() - 20.0f, cr.w - 150.0f, 16.0f },
                               10.5f, theme_.text_muted);

            // Right action button / progress bar
            RectF act_r{ cr.right() - 122.0f, cr.y + 27.0f, 110.0f, 30.0f };
            auto dl_prog = store_.active_download_progress(e.id);
            if (dl_prog) {
                ui_draw::fill_rounded_rect(dc, act_r, 8.0f, theme_.control_idle);
                ui_draw::fill_rounded_rect(dc, { act_r.x, act_r.y, act_r.w * (*dl_prog), act_r.h }, 8.0f, theme_.accent_primary);
                std::string pct = std::to_string(static_cast<int>(std::lround(*dl_prog * 100.0f))) + "%";
                ui_draw::draw_text(dc, gpu_, pct, act_r, 11.5f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (has_upd) {
                PluginCatalogEntry cap = e;
                add_btn(act_r, "Обновить", true, false, [this, cap] {
                    if (cb_.on_install_entry) cb_.on_install_entry(cap);
                });
            } else if (inst) {
                ui_draw::fill_rounded_rect(dc, act_r, 8.0f, theme_.control_idle.with_alpha(0.65f));
                ui_draw::stroke_rounded_rect(dc, act_r, 8.0f, 1.0f, theme_.success.with_alpha(0.55f));
                ui_draw::draw_text(dc, gpu_, "✓ Установлен", act_r, 11.5f, theme_.success,
                                   FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                PluginCatalogEntry cap = e;
                bool needs_consent = (e.trust == PluginTrustLevel::Community && to_lower_ascii(e.kind) != "theme");
                bool confirming = needs_consent && (pending_consent_id_ == e.id);
                add_btn(act_r, confirming ? "Подтвердить" : "Установить", !confirming, confirming, [this, cap, needs_consent, confirming] {
                    if (needs_consent && !confirming) {
                        pending_consent_id_ = cap.id;
                        if (cb_.notify) {
                            cb_.notify("Сторонний нативный плагин",
                                       "«" + cap.name + "» (" + cap.author + ") содержит DLL-код сообщества. Нажмите «Подтвердить», чтобы установить.");
                        }
                        invalidate();
                        return;
                    }
                    pending_consent_id_.clear();
                    if (cb_.on_install_entry) cb_.on_install_entry(cap);
                });
            }

            cy += card_h + 6.0f;
        }
    }

    // Footer: federated registries info + Publish + Add Registry + Open Web Browser
    float fy = H - footer_h - 4.0f;
    std::string reg_info = "Реестров: " + std::to_string(cfg_.plugins.registry_urls.size()) +
                           "  •  overgrid:// активен";
    ui_draw::draw_text(dc, gpu_, reg_info, { px, fy, pw - 446.0f, 30.0f }, 11.5f, theme_.text_muted);

    add_btn({ px + pw - 440.0f, fy, 152.0f, 30.0f }, "+ Опубликовать", true, false, [this] {
        if (cb_.on_publish_plugin) cb_.on_publish_plugin();
    });
    add_btn({ px + pw - 282.0f, fy, 140.0f, 30.0f }, "+ Реестр URL", false, false, [this] {
        if (cb_.on_prompt_add_registry) cb_.on_prompt_add_registry();
    });
    add_btn({ px + pw - 136.0f, fy, 136.0f, 30.0f }, "Веб-каталог ↗", false, false, [this] {
        if (cb_.on_open_web_catalog) cb_.on_open_web_catalog();
    });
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
                    if (cb_.notify) cb_.notify("Плагин", msg_out);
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
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            handled = true;
            if (closing_) return 0;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            auto copy = clicks_;
            for (const auto& c : copy) {
                if (c.r.contains(mouse_dip_.x, mouse_dip_.y)) {
                    if (c.fn) c.fn();
                    return 0;
                }
            }
            if (active_tab_ == Tab::Catalog && !search_rect_.empty() && search_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                search_focused_ = true;
                SetFocus(hwnd_);
                invalidate();
                return 0;
            }
            if (search_focused_) {
                search_focused_ = false;
                invalidate();
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            handled = true;
            int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            if (active_tab_ == Tab::Installed) {
                installed_scroll_ = std::max(0, installed_scroll_ + (delta > 0 ? -1 : 1));
            } else {
                catalog_scroll_ = std::max(0, catalog_scroll_ + (delta > 0 ? -1 : 1));
            }
            invalidate();
            return 0;
        }
        case WM_CHAR: {
            if (active_tab_ == Tab::Catalog && search_focused_) {
                handled = true;
                wchar_t ch = static_cast<wchar_t>(wparam);
                if (ch >= 32 && ch != 0x7F && search_text_.size() < 64) {
                    search_text_.push_back(ch);
                    catalog_scroll_ = 0;
                    invalidate();
                }
                return 0;
            }
            break;
        }
        case WM_KEYDOWN: {
            if (active_tab_ == Tab::Catalog && search_focused_) {
                handled = true;
                if (wparam == VK_ESCAPE) {
                    if (!search_text_.empty()) search_text_.clear();
                    else search_focused_ = false;
                    catalog_scroll_ = 0;
                    invalidate();
                    return 0;
                }
                if (wparam == VK_BACK && !search_text_.empty()) {
                    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) search_text_.clear();
                    else search_text_.pop_back();
                    catalog_scroll_ = 0;
                    invalidate();
                    return 0;
                }
                return 0;
            }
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
                          std::function<void(std::optional<std::string>)> on_done,
                          size_t max_len, float width_dip) {
    bool was_visible = is_visible();
    title_ = title;
    on_done_ = std::move(on_done);
    max_len_ = std::max<size_t>(16, max_len);

    text_ = utf8_to_wide(initial_value);
    if (text_.size() > max_len_) text_.resize(max_len_);
    caret_ = text_.size();
    sel_anchor_ = 0;
    scroll_x_ = 0.0f;
    focused_ = true;
    dragging_text_ = false;
    reset_caret_blink();

    float w_dip = std::clamp(width_dip, 320.0f, 640.0f), h_dip = 154.0f;
    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));
    int px = mon.bounds.left + ((mon.bounds.right - mon.bounds.left) - pw) / 2;
    int py = mon.bounds.top + ((mon.bounds.bottom - mon.bounds.top) - ph) / 2;

    set_bounds(px, py, pw, ph, mon.dpi_scale, nullptr);
    input_rect_ = { 18.0f, 52.0f, w_dip - 36.0f, 34.0f };
    closing_ = false;
    set_click_through(false);
    if (!was_visible) {
        anim_.snap(0.0f);
    }
    anim_.animate_to(1.0f, 25.0f, now_seconds());
    show(true);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    SetTimer(hwnd_, kCaretTimerId, 530, nullptr);
    invalidate();
}

bool BoardNamePopup::tick(double now_sec) {
    if (!anim_.active) return false;
    bool still = anim_.tick(now_sec);
    if (!still && closing_) {
        closing_ = false;
        set_click_through(false);
        hide();
        release_gpu_resources();
    }
    invalidate();
    return still;
}

void BoardNamePopup::close_dialog(bool emit_cancel, bool immediate) {
    if (!is_visible()) return;
    KillTimer(hwnd_, kCaretTimerId);
    dragging_text_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    if (immediate) {
        anim_.snap(0.0f);
        closing_ = false;
        set_click_through(false);
        hide();
        release_gpu_resources();
        if (emit_cancel && cb) cb(std::nullopt);
        return;
    }
    if (!closing_) {
        closing_ = true;
        set_click_through(true);
        anim_.animate_to(0.0f, 27.0f, now_seconds());
        if (!anim_.active) {
            closing_ = false;
            set_click_through(false);
            hide();
            release_gpu_resources();
        } else {
            invalidate();
        }
    }
    if (emit_cancel && cb) cb(std::nullopt);
}

void BoardNamePopup::confirm() {
    KillTimer(hwnd_, kCaretTimerId);
    dragging_text_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    std::string val = wide_to_utf8(text_);
    auto cb = std::move(on_done_);
    on_done_ = nullptr;
    if (!closing_) {
        closing_ = true;
        set_click_through(true);
        anim_.animate_to(0.0f, 27.0f, now_seconds());
        if (!anim_.active) {
            closing_ = false;
            set_click_through(false);
            hide();
            release_gpu_resources();
        } else {
            invalidate();
        }
    }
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
                size_t avail = text_.size() < max_len_ ? (max_len_ - text_.size()) : 0;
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
    float anim_t = anim_.value;
    if (anim_t <= 0.005f) return;

    float sc = lerp(0.95f, 1.0f, anim_t);
    float dy = lerp(8.0f, 0.0f, anim_t);
    dc->SetTransform(
        D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(W * 0.5f, H * 0.5f)) *
        D2D1::Matrix3x2F::Translation(0.0f, dy));
    ui_draw::fill_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t));
    ui_draw::stroke_rounded_rect(dc, { 2, 2, W - 4, H - 4 }, 16.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t));

    ui_draw::draw_text(dc, gpu_, title_, { 18.0f, 14.0f, W - 36.0f, 24.0f }, 14.0f, theme_.text_primary.with_alpha(anim_t), FontStyleKey::SemiBold);

    input_rect_ = { 18.0f, 52.0f, W - 36.0f, 34.0f };
    ui_draw::fill_rounded_rect(dc, input_rect_, 9.0f, theme_.input_bg.with_alpha(theme_.input_bg.a * anim_t));
    ColorF border = focused_ ? theme_.border_accent : theme_.border_subtle;
    ui_draw::stroke_rounded_rect(dc, input_rect_, 9.0f, focused_ ? 1.5f : 1.0f, border.with_alpha(border.a * anim_t));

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
            ui_draw::fill_rounded_rect(dc, sel_r, 4.0f, theme_.accent_primary.with_alpha(0.45f * anim_t));
        }
    }

    if (text_.empty()) {
        ui_draw::draw_text(dc, gpu_, "Введите текст...", text_clip, 13.0f,
                           theme_.text_muted.with_alpha(theme_.text_muted.a * anim_t));
    } else if (layout) {
        ComPtr<ID2D1SolidColorBrush> text_brush;
        if (SUCCEEDED(dc->CreateSolidColorBrush(theme_.text_primary.with_alpha(anim_t).d2d(), &text_brush))) {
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
                ui_draw::fill_rounded_rect(dc, caret_r, 0.75f, theme_.text_primary.with_alpha(anim_t));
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
            if (closing_) return 0;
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
            if (closing_) return 0;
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
                if (text_.size() < max_len_) {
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

// ============================================================================
// ContextMenuPopup (SDK v4 native themed context menu)
// ============================================================================
ContextMenuPopup::ContextMenuPopup(GpuContext& gpu, const ThemePalette& theme)
    : DCompWindow(gpu), theme_(theme) {}

bool ContextMenuPopup::create(HINSTANCE hinst) {
    return create_window(
        hinst,
        L"OvergridNativeContextMenu",
        L"Overgrid Menu",
        WS_POPUP,
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        -32000, -32000, 180, 120);
}

void ContextMenuPopup::open(const MonitorInfo& mon, POINT screen_px, std::string plugin_id,
                            std::vector<PluginMenuItem> items,
                            std::function<void(int item_id)> on_select,
                            std::function<void()> on_closed) {
    if (items.empty() || !hwnd_) {
        close_menu();
        return;
    }

    owner_plugin_id_ = std::move(plugin_id);
    items_ = std::move(items);
    on_select_ = std::move(on_select);
    on_closed_ = std::move(on_closed);
    hovered_index_ = -1;
    mouse_dip_ = { -10000.0f, -10000.0f };

    constexpr float kPadY = 8.0f;
    constexpr float kItemH = 30.0f;
    constexpr float kSepH = 9.0f;

    float max_label_w = 130.0f;
    bool any_check_or_icon = false;
    for (const auto& it : items_) {
        if (it.is_separator) continue;
        if (it.is_checked || !it.icon.empty()) any_check_or_icon = true;
        float est_w = static_cast<float>(it.label.size()) * 6.8f;
        if (est_w > max_label_w) max_label_w = est_w;
    }

    float w_dip = std::clamp(max_label_w + (any_check_or_icon ? 56.0f : 36.0f), 160.0f, 340.0f);
    float h_dip = kPadY * 2.0f;
    for (const auto& it : items_) {
        h_dip += it.is_separator ? kSepH : kItemH;
    }
    h_dip = std::clamp(h_dip, 36.0f, 520.0f);

    int pw = static_cast<int>(std::lround(w_dip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(h_dip * mon.dpi_scale));
    int pad = static_cast<int>(std::lround(8.0f * mon.dpi_scale));

    int tx = screen_px.x;
    int ty = screen_px.y;
    if (tx + pw > mon.bounds.right - pad) tx = std::max<int>(mon.bounds.left + pad, screen_px.x - pw);
    if (ty + ph > mon.bounds.bottom - pad) ty = std::max<int>(mon.bounds.top + pad, screen_px.y - ph);
    if (tx < mon.bounds.left + pad) tx = mon.bounds.left + pad;
    if (ty < mon.bounds.top + pad) ty = mon.bounds.top + pad;

    set_bounds(tx, ty, pw, ph, mon.dpi_scale, nullptr);
    bool was_visible = is_visible();
    closing_ = false;
    set_click_through(false);
    if (!was_visible) {
        anim_.snap(0.0f);
    }
    anim_.animate_to(1.0f, 30.0f, now_seconds());
    show(true);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    invalidate();
}

void ContextMenuPopup::close_menu(bool immediate) {
    if (!is_visible() && items_.empty()) return;
    auto closed_cb = std::move(on_closed_);
    on_select_ = nullptr;
    on_closed_ = nullptr;
    if (immediate) {
        anim_.snap(0.0f);
        closing_ = false;
        set_click_through(false);
        hide();
        owner_plugin_id_.clear();
        items_.clear();
        hits_.clear();
        hovered_index_ = -1;
        if (closed_cb) closed_cb();
        return;
    }
    if (!closing_) {
        closing_ = true;
        set_click_through(true);
        anim_.animate_to(0.0f, 32.0f, now_seconds());
        if (!anim_.active) {
            closing_ = false;
            set_click_through(false);
            hide();
            owner_plugin_id_.clear();
            items_.clear();
            hits_.clear();
            hovered_index_ = -1;
        } else {
            invalidate();
        }
    }
    if (closed_cb) closed_cb();
}

void ContextMenuPopup::close_for_plugin(const std::string& plugin_id) {
    if (!owner_plugin_id_.empty() && owner_plugin_id_ == plugin_id) {
        close_menu(true);
    }
}

bool ContextMenuPopup::contains_screen_point(int sx, int sy) const {
    if (!is_visible()) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd_, &rc)) return false;
    return sx >= rc.left && sx <= rc.right && sy >= rc.top && sy <= rc.bottom;
}

bool ContextMenuPopup::tick(double now_sec) {
    if (!anim_.active) return false;
    bool still = anim_.tick(now_sec);
    if (!still && closing_) {
        closing_ = false;
        set_click_through(false);
        hide();
        owner_plugin_id_.clear();
        items_.clear();
        hits_.clear();
        hovered_index_ = -1;
    }
    invalidate();
    return still;
}

void ContextMenuPopup::on_render(ID2D1DeviceContext* dc, float W, float H) {
    hits_.clear();
    float anim_t = anim_.value;
    if (items_.empty() || anim_t <= 0.01f) return;

    float sc = lerp(0.95f, 1.0f, anim_t);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(0.0f, 0.0f)));

    RectF shell{ 1.5f, 1.5f, std::max(1.0f, W - 3.0f), std::max(1.0f, H - 3.0f) };
    ui_draw::fill_rounded_rect(dc, shell, 12.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * anim_t));
    ui_draw::stroke_rounded_rect(dc, shell, 12.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * anim_t));

    bool any_lead = false;
    for (const auto& it : items_) {
        if (!it.is_separator && (it.is_checked || !it.icon.empty())) {
            any_lead = true;
            break;
        }
    }

    float y = 8.0f;
    constexpr float kItemH = 30.0f;
    constexpr float kSepH = 9.0f;

    for (size_t i = 0; i < items_.size(); ++i) {
        const auto& it = items_[i];
        if (it.is_separator) {
            ui_draw::fill_rounded_rect(dc, { 12.0f, y + 4.0f, W - 24.0f, 1.0f }, 0.5f,
                                       theme_.border_subtle.with_alpha(0.65f * anim_t));
            y += kSepH;
            continue;
        }

        RectF row{ 6.0f, y, W - 12.0f, kItemH };
        bool hov = !it.is_disabled && row.contains(mouse_dip_.x, mouse_dip_.y);
        if (hov) {
            ui_draw::fill_rounded_rect(dc, row, 7.0f, theme_.control_hover.with_alpha(anim_t));
        }

        ColorF fg = it.is_disabled ? theme_.text_muted : theme_.text_primary;
        fg = fg.with_alpha(fg.a * anim_t);

        float text_x = row.x + 10.0f;
        if (any_lead) {
            RectF lead_r{ row.x + 8.0f, row.y + 6.0f, 18.0f, 18.0f };
            if (it.is_checked) {
                ui_draw::draw_icon(dc, ui_draw::IconId::Check, lead_r.inset(2.0f, 2.0f),
                                   theme_.accent_glow.with_alpha(anim_t), 2.0f);
            } else if (!it.icon.empty()) {
                ui_draw::draw_text(dc, gpu_, it.icon, lead_r, 12.0f, fg, FontStyleKey::Regular,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            text_x = row.x + 30.0f;
        }

        ui_draw::draw_text(dc, gpu_, it.label,
                           { text_x, row.y, std::max(1.0f, row.right() - text_x - 10.0f), row.h },
                           12.5f, fg, FontStyleKey::Regular,
                           DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        hits_.push_back({ row, it.id, it.is_disabled });
        y += kItemH;
    }

    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

LRESULT ContextMenuPopup::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_ACTIVATE: {
            if (LOWORD(wparam) == WA_INACTIVE && is_open()) {
                close_menu();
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
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            int next_hov = -1;
            for (size_t i = 0; i < hits_.size(); ++i) {
                if (!hits_[i].disabled && hits_[i].rect.contains(mouse_dip_.x, mouse_dip_.y)) {
                    next_hov = static_cast<int>(i);
                    break;
                }
            }
            if (next_hov != hovered_index_) {
                hovered_index_ = next_hov;
                invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            handled = true;
            tracking_mouse_ = false;
            mouse_dip_ = { -10000.0f, -10000.0f };
            if (hovered_index_ != -1) {
                hovered_index_ = -1;
                invalidate();
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            handled = true;
            if (closing_) return 0;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            int picked_id = 0;
            bool picked = false;
            for (const auto& h : hits_) {
                if (!h.disabled && h.rect.contains(mouse_dip_.x, mouse_dip_.y)) {
                    picked_id = h.item_id;
                    picked = true;
                    break;
                }
            }
            auto sel_cb = on_select_;
            close_menu();
            if (picked && picked_id > 0 && sel_cb) {
                sel_cb(picked_id);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (wparam == VK_ESCAPE) {
                handled = true;
                close_menu();
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
