#include "ui/dock_bar_window.hpp"
#include "render/ui_draw.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace overgrid {

namespace {
constexpr const wchar_t* kEdgeTriggerClass = L"OvergridNativeEdgeTrigger";

void call_dock_icon_seh(OvergridDockIconRenderFn fn, float w, float h, int act, int hov,
                        const OvergridDrawApi* api, void* ud) {
    __try { fn(w, h, act, hov, api, ud); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void call_dock_drawer_seh(OvergridDockDrawerRenderFn fn, float w, float h,
                          const OvergridDrawApi* api, void* ud) {
    __try { fn(w, h, api, ud); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

int call_dock_click_seh(OvergridDockDrawerClickFn fn, float lx, float ly, float w, float h, void* ud) {
    __try { return fn(lx, ly, w, h, ud); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

std::string vk_to_key_name(uint32_t vk) {
    if (vk == VK_SPACE) return "Space";
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, static_cast<char>(vk));
    if (vk == VK_TAB) return "Tab";
    if (vk == VK_RETURN) return "Enter";
    if (vk == VK_OEM_3) return "`";
    wchar_t name[64]{};
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 64) > 0) {
        return wide_to_utf8(name);
    }
    return "Key" + std::to_string(vk);
}
} // namespace

DockBarWindow::DockBarWindow(GpuContext& gpu, OverlayConfig& cfg, MonitorCache& monitors,
                             ThemePalette& theme, PluginManager& plugins, Callbacks cb)
    : DCompWindow(gpu), cfg_(cfg), monitors_(monitors), theme_(theme), plugins_(plugins), cb_(std::move(cb)) {
    pending_cols_ = cfg_.active_board().grid_columns;
    pending_rows_ = cfg_.active_board().grid_rows;
    auto_revealed_ = !cfg_.dock_bar_auto_hide;
    reveal_t_ = auto_revealed_ ? 1.0f : 0.0f;
    reveal_from_ = reveal_t_;
    reveal_to_ = reveal_t_;
}

DockBarWindow::~DockBarWindow() {
    if (edge_trigger_hwnd_) {
        DestroyWindow(edge_trigger_hwnd_);
        edge_trigger_hwnd_ = nullptr;
    }
}

bool DockBarWindow::create(HINSTANCE hinst) {
    create_edge_trigger(hinst);
    return create_window(
        hinst,
        L"OvergridNativeDockBar",
        L"Overgrid DockBar",
        WS_POPUP,
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        0, 0, 560, 62);
}

void DockBarWindow::create_edge_trigger(HINSTANCE hinst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(hinst, kEdgeTriggerClass, &wc)) {
        wc.lpfnWndProc = &DockBarWindow::trigger_wnd_proc;
        wc.hInstance = hinst;
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kEdgeTriggerClass;
        RegisterClassExW(&wc);
    }
    // Nearly invisible 8px layered trigger window — fires WM_MOUSEMOVE with 0% CPU polling!
    edge_trigger_hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED,
        kEdgeTriggerClass, L"", WS_POPUP,
        0, 0, 100, 8, nullptr, nullptr, hinst, this);
    if (edge_trigger_hwnd_) {
        SetLayeredWindowAttributes(edge_trigger_hwnd_, 0, 2, LWA_ALPHA);
    }
}

LRESULT CALLBACK DockBarWindow::trigger_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    DockBarWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = reinterpret_cast<DockBarWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DockBarWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (msg == WM_NCHITTEST) return HTCLIENT;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        FillRect(hdc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (self && (msg == WM_MOUSEMOVE || msg == WM_NCMOUSEMOVE)) {
        if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
            self->reveal_auto_hidden();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void DockBarWindow::update_edge_trigger_bounds() {
    if (!edge_trigger_hwnd_) return;
    if (!overlay_open_ || !cfg_.dock_bar_auto_hide || auto_revealed_) {
        ShowWindow(edge_trigger_hwnd_, SW_HIDE);
        return;
    }
    const RECT& mb = cur_mon_.bounds;
    int mw = mb.right - mb.left;
    int mh = mb.bottom - mb.top;
    int t = std::max<int>(6, static_cast<int>(std::lround(8.0f * cur_mon_.dpi_scale)));

    int x = mb.left, y = mb.top, w = mw, h = t;
    switch (cfg_.dock_bar_edge) {
        case DockEdge::Top:    x = mb.left; y = mb.top; w = mw; h = t; break;
        case DockEdge::Bottom: x = mb.left; y = mb.bottom - t; w = mw; h = t; break;
        case DockEdge::Left:   x = mb.left; y = mb.top; w = t; h = mh; break;
        case DockEdge::Right:  x = mb.right - t; y = mb.top; w = t; h = mh; break;
    }
    SetWindowPos(edge_trigger_hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

bool DockBarWindow::is_at_screen_edge(int sx, int sy) const {
    const RECT& mb = cur_mon_.bounds;
    int edge_px = std::max<int>(7, static_cast<int>(std::lround(8.0f * cur_mon_.dpi_scale)));
    switch (cfg_.dock_bar_edge) {
        case DockEdge::Top:    return sx >= mb.left && sx <= mb.right && sy >= mb.top && sy <= mb.top + edge_px;
        case DockEdge::Bottom: return sx >= mb.left && sx <= mb.right && sy <= mb.bottom && sy >= mb.bottom - edge_px;
        case DockEdge::Left:   return sy >= mb.top && sy <= mb.bottom && sx >= mb.left && sx <= mb.left + edge_px;
        case DockEdge::Right:  return sy >= mb.top && sy <= mb.bottom && sx <= mb.right && sx >= mb.right - edge_px;
    }
    return false;
}

void DockBarWindow::start_reveal_anim(bool target_visible, bool immediate) {
    float target = target_visible ? 1.0f : 0.0f;
    if (immediate) {
        reveal_anim_active_ = false;
        reveal_t_ = target;
        reveal_from_ = target;
        reveal_to_ = target;
    } else {
        reveal_anim_active_ = true;
        reveal_anim_start_ = now_seconds();
        reveal_from_ = reveal_t_;
        reveal_to_ = target;
    }
    invalidate();
}

void DockBarWindow::start_drawer_anim(DockTab target_tab, bool immediate, const std::string& plugin_tab_id) {
    DockTab prev_tab = active_tab_;
    std::string prev_pid = active_plugin_tab_id_;
    active_tab_ = target_tab;
    active_plugin_tab_id_ = (target_tab == DockTab::PluginTab) ? plugin_tab_id : "";

    if (target_tab != DockTab::None) {
        rendered_tab_ = target_tab;
        if (target_tab == DockTab::PluginTab) rendered_plugin_tab_id_ = plugin_tab_id;
    } else {
        cancel_hotkey_recording();
    }

    bool opening_or_open = (target_tab != DockTab::None);
    float target = opening_or_open ? 1.0f : 0.0f;

    if (immediate) {
        drawer_anim_active_ = false;
        drawer_t_ = target;
        drawer_from_ = target;
        drawer_to_ = target;
        tab_anim_active_ = false;
        tab_t_ = 1.0f;
        if (!opening_or_open) {
            rendered_tab_ = DockTab::None;
            rendered_plugin_tab_id_.clear();
        }
    } else {
        bool switched = opening_or_open && prev_tab != DockTab::None &&
                        (prev_tab != target_tab || prev_pid != active_plugin_tab_id_);
        if (switched) {
            tab_anim_active_ = true;
            tab_anim_start_ = now_seconds();
            tab_t_ = 0.0f;
        }
        drawer_anim_active_ = true;
        drawer_anim_start_ = now_seconds();
        drawer_from_ = drawer_t_;
        drawer_to_ = target;
    }

    // Ensure window bounds are large enough before expanding, or shrink when immediately closed
    int x, y, w, h;
    compute_window_rect(x, y, w, h);
    if (is_visible()) {
        set_bounds(x, y, w, h, cur_mon_.dpi_scale, HWND_TOPMOST);
    }
    invalidate();
    if (cb_.on_visibility_changed) cb_.on_visibility_changed(auto_revealed_);
}

bool DockBarWindow::tick(double now_sec) {
    bool any = false;

    if (reveal_anim_active_) {
        bool showing = reveal_to_ > reveal_from_;
        double dur = showing ? 0.28 : 0.22;
        float t = static_cast<float>((now_sec - reveal_anim_start_) / dur);
        if (t >= 1.0f) {
            reveal_anim_active_ = false;
            reveal_t_ = reveal_to_;
            if (!auto_revealed_ && cfg_.dock_bar_auto_hide) {
                hide();
                update_edge_trigger_bounds();
                if (cb_.on_visibility_changed) cb_.on_visibility_changed(false);
            }
        } else {
            float e = showing ? ease_out_quint(t) : ease_in_out_cubic(t);
            reveal_t_ = lerp(reveal_from_, reveal_to_, e);
            any = true;
        }
        invalidate();
    }

    if (drawer_anim_active_) {
        bool opening = drawer_to_ > drawer_from_;
        double dur = opening ? 0.27 : 0.20;
        float t = static_cast<float>((now_sec - drawer_anim_start_) / dur);
        if (t >= 1.0f) {
            drawer_anim_active_ = false;
            drawer_t_ = drawer_to_;
            if (active_tab_ == DockTab::None) {
                rendered_tab_ = DockTab::None;
                // Shrink window back tightly to pill size once drawer finishes collapsing
                int x, y, w, h;
                compute_window_rect(x, y, w, h);
                if (is_visible()) set_bounds(x, y, w, h, cur_mon_.dpi_scale, HWND_TOPMOST);
            }
        } else {
            float e = opening ? ease_out_quint(t) : ease_in_out_cubic(t);
            drawer_t_ = lerp(drawer_from_, drawer_to_, e);
            any = true;
        }
        invalidate();
    }

    if (tab_anim_active_) {
        float t = static_cast<float>((now_sec - tab_anim_start_) / 0.19);
        if (t >= 1.0f) {
            tab_anim_active_ = false;
            tab_t_ = 1.0f;
        } else {
            tab_t_ = ease_out_quart(t);
            any = true;
        }
        invalidate();
    }

    if (plugin_drawer_anim_requested_) {
        plugin_drawer_anim_requested_ = false;
        invalidate();
        any = true;
    }

    return any;
}

void DockBarWindow::reveal_auto_hidden() {
    reveal_posted_ = false;
    if (auto_revealed_ || !overlay_open_) return;
    cancel_auto_hide_check();
    auto_revealed_ = true;
    int x, y, w, h;
    compute_window_rect(x, y, w, h);
    set_bounds(x, y, w, h, cur_mon_.dpi_scale, HWND_TOPMOST);
    show(false);
    update_edge_trigger_bounds();
    start_reveal_anim(true, false);
    if (cb_.on_visibility_changed) cb_.on_visibility_changed(true);
}

void DockBarWindow::schedule_auto_hide_check() {
    if (!hwnd_ || !cfg_.dock_bar_auto_hide || !auto_revealed_ || hide_timer_armed_) return;
    hide_timer_armed_ = true;
    SetTimer(hwnd_, kAutoHideTimerId, 320, nullptr);
}

void DockBarWindow::cancel_auto_hide_check() {
    if (hwnd_ && hide_timer_armed_) {
        KillTimer(hwnd_, kAutoHideTimerId);
    }
    hide_timer_armed_ = false;
}

void DockBarWindow::on_autohide_toggled() {
    cancel_auto_hide_check();
    reveal_posted_ = false;
    auto_revealed_ = true;
    start_reveal_anim(true, false);
    update_placement(overlay_open_);
    if (cfg_.dock_bar_auto_hide && overlay_open_) {
        POINT cur{};
        if (GetCursorPos(&cur) && !contains_screen_point_halo(cur.x, cur.y, 16) && !is_at_screen_edge(cur.x, cur.y)) {
            schedule_auto_hide_check();
        }
    }
}

void DockBarWindow::on_global_mouse_move(int sx, int sy) {
    if (!overlay_open_ || !cfg_.dock_bar_auto_hide || !hwnd_) return;

    bool at_edge = is_at_screen_edge(sx, sy);
    if (!auto_revealed_) {
        if (at_edge && !reveal_posted_ && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
            reveal_posted_ = true;
            PostMessageW(hwnd_, kMsgEdgeReveal, 0, 0);
        }
        return;
    }

    int halo = static_cast<int>(std::lround(16.0f * dpi_scale_));
    bool busy = (record_target_ != HotkeyRecordTarget::None) || dragging_slider_ || ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
    if (at_edge || busy || contains_screen_point_halo(sx, sy, halo)) {
        if (hide_timer_armed_) {
            PostMessageW(hwnd_, kMsgEdgeCancelHide, 0, 0);
        }
    } else if (!hide_timer_armed_) {
        PostMessageW(hwnd_, kMsgEdgeArmHide, 0, 0);
    }
}

void DockBarWindow::compute_window_rect(int& x, int& y, int& w, int& h) {
    cur_mon_ = monitors_.get(cfg_.monitor_index);
    const RECT& mb = cur_mon_.bounds;
    float s = cur_mon_.dpi_scale;
    bool vertical = (cfg_.dock_bar_edge == DockEdge::Left || cfg_.dock_bar_edge == DockEdge::Right);

    constexpr float kEarPad = 24.0f; // Room for concave ears fusing smoothly into the screen bezel
    float extra_tabs = static_cast<float>(plugins_.dock_tabs().size());
    float pill_w = vertical ? 58.0f : (524.0f + extra_tabs * 45.0f + static_cast<float>(plugins_.dock_badges().size()) * 64.0f);
    float pill_h = vertical ? (356.0f + extra_tabs * 42.0f) : 56.0f;

    bool has_drawer = (active_tab_ != DockTab::None || rendered_tab_ != DockTab::None || drawer_t_ > 0.01f);
    DockTab dt = active_tab_ != DockTab::None ? active_tab_ : rendered_tab_;
    float drawer_w = 0.0f, drawer_h = 0.0f;
    if (has_drawer && dt != DockTab::None) {
        if (dt == DockTab::PluginTab) {
            const std::string& pid = (active_tab_ == DockTab::PluginTab) ? active_plugin_tab_id_ : rendered_plugin_tab_id_;
            if (const auto* pt = plugins_.find_dock_tab(pid)) {
                drawer_w = vertical ? std::min(610.0f, pt->drawer_width) : pt->drawer_width;
                drawer_h = pt->drawer_height;
            } else {
                drawer_w = 560.0f;
                drawer_h = 210.0f;
            }
        } else {
            drawer_w = vertical ? 610.0f : 670.0f;
            drawer_h = dt == DockTab::Settings ? 518.0f : (dt == DockTab::Board ? 276.0f : 196.0f);
        }
    }

    float total_w_dip = vertical
        ? (pill_w + drawer_w + 6.0f)
        : (std::max(pill_w, drawer_w) + kEarPad * 2.0f);
    float total_h_dip = vertical
        ? (std::max(pill_h, drawer_h) + kEarPad * 2.0f)
        : (pill_h + drawer_h + 6.0f);

    w = static_cast<int>(std::lround(total_w_dip * s));
    h = static_cast<int>(std::lround(total_h_dip * s));
    int mw = mb.right - mb.left;
    int mh = mb.bottom - mb.top;

    switch (cfg_.dock_bar_edge) {
        case DockEdge::Top:
            x = mb.left + (mw - w) / 2;
            y = mb.top;
            break;
        case DockEdge::Bottom:
            x = mb.left + (mw - w) / 2;
            y = mb.bottom - h;
            break;
        case DockEdge::Left:
            x = mb.left;
            y = mb.top + (mh - h) / 2;
            break;
        case DockEdge::Right:
            x = mb.right - w;
            y = mb.top + (mh - h) / 2;
            break;
    }
}

void DockBarWindow::update_placement(bool overlay_open) {
    bool was_open = overlay_open_;
    overlay_open_ = overlay_open;
    pending_cols_ = cfg_.active_board().grid_columns;
    pending_rows_ = cfg_.active_board().grid_rows;

    if (!overlay_open_) {
        start_drawer_anim(DockTab::None, true);
        cancel_auto_hide_check();
        start_reveal_anim(false, true);
        hide();
        update_edge_trigger_bounds();
        return;
    }

    if (!cfg_.dock_bar_auto_hide) {
        auto_revealed_ = true;
    }

    int x, y, w, h;
    compute_window_rect(x, y, w, h);

    if (cfg_.dock_bar_auto_hide && !auto_revealed_) {
        if (!reveal_anim_active_) {
            hide();
            update_edge_trigger_bounds();
        }
        return;
    }

    set_bounds(x, y, w, h, cur_mon_.dpi_scale, HWND_TOPMOST);
    show(false);
    if (!was_open && !cfg_.dock_bar_auto_hide) {
        reveal_t_ = 0.0f;
        start_reveal_anim(true, false);
    } else if (!reveal_anim_active_) {
        reveal_t_ = 1.0f;
    }
    update_edge_trigger_bounds();
    invalidate();
}

void DockBarWindow::close_drawer() {
    if (active_tab_ == DockTab::None) return;
    start_drawer_anim(DockTab::None, false);
}

void DockBarWindow::cancel_hotkey_recording() {
    if (record_target_ != HotkeyRecordTarget::None) {
        record_target_ = HotkeyRecordTarget::None;
        status_hint_.clear();
        invalidate();
    }
}

bool DockBarWindow::contains_screen_point(int sx, int sy) const {
    return contains_screen_point_halo(sx, sy, 0);
}

bool DockBarWindow::contains_screen_point_halo(int sx, int sy, int halo_px) const {
    if (!hwnd_ || !IsWindowVisible(hwnd_)) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd_, &rc)) return false;
    return sx >= rc.left - halo_px && sx <= rc.right + halo_px &&
           sy >= rc.top - halo_px && sy <= rc.bottom + halo_px;
}

void DockBarWindow::raise_above_all() {
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (edge_trigger_hwnd_ && IsWindowVisible(edge_trigger_hwnd_)) {
        SetWindowPos(edge_trigger_hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void DockBarWindow::on_render(ID2D1DeviceContext* dc, float W, float H) {
    click_regions_.clear();
    slider_regions_.clear();

    if (reveal_t_ <= 0.005f) return;

    bool vertical = (cfg_.dock_bar_edge == DockEdge::Left || cfg_.dock_bar_edge == DockEdge::Right);
    constexpr float kEarR = 22.0f;
    float extra_tabs = static_cast<float>(plugins_.dock_tabs().size());
    float pill_w = vertical ? 58.0f : (524.0f + extra_tabs * 45.0f + static_cast<float>(plugins_.dock_badges().size()) * 64.0f);
    float pill_h = vertical ? (356.0f + extra_tabs * 42.0f) : 56.0f;

    DockTab dt = active_tab_ != DockTab::None ? active_tab_ : rendered_tab_;
    float target_dw = 0.0f, target_dh = 0.0f;
    if (dt != DockTab::None) {
        if (dt == DockTab::PluginTab) {
            const std::string& pid = (active_tab_ == DockTab::PluginTab) ? active_plugin_tab_id_ : rendered_plugin_tab_id_;
            if (const auto* pt = plugins_.find_dock_tab(pid)) {
                target_dw = vertical ? std::min(610.0f, pt->drawer_width) : pt->drawer_width;
                target_dh = pt->drawer_height;
            } else {
                target_dw = 560.0f;
                target_dh = 210.0f;
            }
        } else {
            target_dw = vertical ? 610.0f : 670.0f;
            target_dh = dt == DockTab::Settings ? 518.0f : (dt == DockTab::Board ? 276.0f : 196.0f);
        }
    }
    plugin_drawer_rect_ = {};
    plugin_drawer_anim_requested_ = false;

    float cur_dw = target_dw * drawer_t_;
    float cur_dh = target_dh * drawer_t_;

    float shell_w = vertical ? (pill_w + cur_dw) : lerp(pill_w, std::max(pill_w, target_dw), drawer_t_);
    float shell_h = vertical ? lerp(pill_h, std::max(pill_h, target_dh), drawer_t_) : (pill_h + cur_dh);

    // Organic slide-out directly from behind the screen bezel!
    float slide_dx = 0.0f, slide_dy = 0.0f;
    float inv = 1.0f - reveal_t_;
    switch (cfg_.dock_bar_edge) {
        case DockEdge::Top:    slide_dy = -(shell_h + 6.0f) * inv; break;
        case DockEdge::Bottom: slide_dy =  (shell_h + 6.0f) * inv; break;
        case DockEdge::Left:   slide_dx = -(shell_w + 6.0f) * inv; break;
        case DockEdge::Right:  slide_dx =  (shell_w + 6.0f) * inv; break;
    }

    dc->SetTransform(D2D1::Matrix3x2F::Translation(slide_dx, slide_dy));

    RectF shell_r{};
    RectF pill_r{};
    RectF drawer_r{};

    switch (cfg_.dock_bar_edge) {
        case DockEdge::Top:
            shell_r = { (W - shell_w) * 0.5f, 0.0f, shell_w, shell_h };
            pill_r = { (W - pill_w) * 0.5f, 2.0f, pill_w, pill_h - 2.0f };
            if (cur_dh > 8.0f) drawer_r = { shell_r.x, pill_h, shell_r.w, cur_dh };
            break;
        case DockEdge::Bottom:
            shell_r = { (W - shell_w) * 0.5f, H - shell_h, shell_w, shell_h };
            pill_r = { (W - pill_w) * 0.5f, H - pill_h, pill_w, pill_h - 2.0f };
            if (cur_dh > 8.0f) drawer_r = { shell_r.x, shell_r.y, shell_r.w, cur_dh };
            break;
        case DockEdge::Left:
            shell_r = { 0.0f, (H - shell_h) * 0.5f, shell_w, shell_h };
            pill_r = { 2.0f, (H - pill_h) * 0.5f, pill_w - 2.0f, pill_h };
            if (cur_dw > 8.0f) drawer_r = { pill_w, shell_r.y, cur_dw, shell_r.h };
            break;
        case DockEdge::Right:
            shell_r = { W - shell_w, (H - shell_h) * 0.5f, shell_w, shell_h };
            pill_r = { W - pill_w, (H - pill_h) * 0.5f, pill_w - 2.0f, pill_h };
            if (cur_dw > 8.0f) drawer_r = { shell_r.x, shell_r.y, cur_dw, shell_r.h };
            break;
    }

    // Draw ONE seamless edge-fused Caelestia silhouette with concave fillets merging into the screen bezel!
    float vis_alpha = std::clamp(reveal_t_ * 1.15f, 0.0f, 1.0f);
    ui_draw::draw_edge_fused_shell(
        dc, gpu_, shell_r, static_cast<int>(cfg_.dock_bar_edge),
        24.0f, kEarR,
        theme_.surface_base.with_alpha(theme_.surface_base.a * vis_alpha),
        theme_.border_subtle.with_alpha(theme_.border_subtle.a * vis_alpha));

    auto add_btn = [&](RectF r, std::string_view label, ui_draw::IconId* icon, bool active, bool danger,
                       std::function<void()> fn, float radius = 10.0f, float fsz = 12.0f) {
        bool hov = r.contains(mouse_dip_.x, mouse_dip_.y);
        ui_draw::draw_button(dc, gpu_, theme_, r, label, icon, hov, active, danger, radius, fsz);
        click_regions_.push_back({ r, std::move(fn), "" });
    };

    if (!vertical) {
        float x = pill_r.x + 14.0f;
        float cy = pill_r.y + pill_r.h * 0.5f;

        // Active board name badge
        RectF br{ x, cy - 17.0f, 118.0f, 34.0f };
        ui_draw::fill_rounded_rect(dc, br, 11.0f, theme_.surface_header);
        ui_draw::stroke_rounded_rect(dc, br, 11.0f, 1.0f, theme_.border_subtle);
        ui_draw::draw_text(dc, gpu_, "● " + cfg_.active_board().name, br.inset(10.0f, 0.0f), 12.0f, theme_.text_primary, FontStyleKey::SemiBold);
        click_regions_.push_back({ br, [this] {
            start_drawer_anim(active_tab_ == DockTab::Board ? DockTab::None : DockTab::Board, false);
        }, "board_pill" });
        x = br.right() + 10.0f;

        // Nav group (Board, Settings, Plugins)
        auto nav_btn = [&](ui_draw::IconId ic, DockTab tab) {
            RectF r{ x, cy - 18.0f, 40.0f, 36.0f };
            add_btn(r, "", &ic, active_tab_ == tab, false, [this, tab] {
                start_drawer_anim(active_tab_ == tab ? DockTab::None : tab, false);
            });
            x += 45.0f;
        };
        nav_btn(ui_draw::IconId::Board, DockTab::Board);
        nav_btn(ui_draw::IconId::Settings, DockTab::Settings);
        nav_btn(ui_draw::IconId::Plugins, DockTab::Plugins);

        // Plugin-integrated DockBar tabs (first-class buttons right alongside Settings & Plugins!)
        plugin_draw_cache_.ensure_valid(gpu_.device_generation());
        for (const auto& ptab : plugins_.dock_tabs()) {
            RectF r{ x, cy - 18.0f, 40.0f, 36.0f };
            bool is_act = (active_tab_ == DockTab::PluginTab && active_plugin_tab_id_ == ptab.full_id);
            bool is_hov = r.contains(mouse_dip_.x, mouse_dip_.y);
            ui_draw::draw_button(dc, gpu_, theme_, r, "", nullptr, is_hov, is_act, false, 10.0f, 12.0f);
            if (ptab.on_render_icon) {
                PluginDrawBridge ibridge{ dc, &gpu_, &theme_, &plugin_draw_cache_, r.x, r.y, false };
                OvergridDrawApi iapi = ibridge.build_api(is_hov ? (mouse_dip_.x - r.x) : -10000.0f,
                                                         is_hov ? (mouse_dip_.y - r.y) : -10000.0f, now_seconds());
                call_dock_icon_seh(ptab.on_render_icon, r.w, r.h, is_act ? 1 : 0, is_hov ? 1 : 0, &iapi, ptab.user_data);
                if (ibridge.anim_requested) plugin_drawer_anim_requested_ = true;
            }
            std::string tid = ptab.full_id;
            click_regions_.push_back({ r, [this, tid, is_act] {
                if (is_act) start_drawer_anim(DockTab::None, false);
                else start_drawer_anim(DockTab::PluginTab, false, tid);
            }, "ptab_" + tid });
            x += 45.0f;
        }

        // Divider
        ui_draw::fill_rounded_rect(dc, { x + 4.0f, cy - 11.0f, 1.5f, 22.0f }, 0.75f, theme_.border_subtle);
        x += 14.0f;

        // Plugin dock badges
        for (const auto& badge : plugins_.dock_badges()) {
            RectF pr{ x, cy - 15.0f, 56.0f, 30.0f };
            ui_draw::fill_rounded_rect(dc, pr, 9.0f, theme_.accent_soft);
            ui_draw::stroke_rounded_rect(dc, pr, 9.0f, 1.0f, theme_.border_subtle);
            ui_draw::draw_text(dc, gpu_, badge.label, pr.inset(4.0f, 0.0f), 11.0f, theme_.accent_glow,
                               FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (badge.on_click) {
                auto fn = badge.on_click;
                auto ud = badge.user_data;
                click_regions_.push_back({ pr, [fn, ud] { fn(ud); }, "pbadge" });
            }
            x += 62.0f;
        }

        // Quick actions (+, Pin, Hide, Exit)
        ui_draw::IconId i_plus = ui_draw::IconId::Plus;
        ui_draw::IconId i_pin = cfg_.dock_bar_auto_hide ? ui_draw::IconId::PinOff : ui_draw::IconId::Pin;
        ui_draw::IconId i_hide = ui_draw::IconId::Hide;
        ui_draw::IconId i_exit = ui_draw::IconId::Power;

        add_btn({ x, cy - 18.0f, 40.0f, 36.0f }, "", &i_plus, false, false, [this] { if (cb_.on_add_tile) cb_.on_add_tile(); });
        x += 45.0f;
        add_btn({ x, cy - 18.0f, 40.0f, 36.0f }, "", &i_pin, cfg_.dock_bar_auto_hide, false, [this] { if (cb_.on_toggle_autohide) cb_.on_toggle_autohide(); });
        x += 45.0f;
        add_btn({ x, cy - 18.0f, 40.0f, 36.0f }, "", &i_hide, false, false, [this] { if (cb_.on_hide_overlay) cb_.on_hide_overlay(); });
        x += 45.0f;
        add_btn({ x, cy - 18.0f, 40.0f, 36.0f }, "", &i_exit, false, true, [this] { if (cb_.on_exit_app) cb_.on_exit_app(); });
    } else {
        // Vertical Left/Right rail fused into side edge
        float cx = pill_r.x + pill_r.w * 0.5f;
        float y = pill_r.y + 14.0f;
        auto vbtn = [&](ui_draw::IconId ic, bool active, bool danger, std::function<void()> fn) {
            RectF r{ cx - 18.0f, y, 36.0f, 36.0f };
            add_btn(r, "", &ic, active, danger, std::move(fn));
            y += 42.0f;
        };
        vbtn(ui_draw::IconId::Board, active_tab_ == DockTab::Board, false, [this] { start_drawer_anim(active_tab_ == DockTab::Board ? DockTab::None : DockTab::Board, false); });
        vbtn(ui_draw::IconId::Settings, active_tab_ == DockTab::Settings, false, [this] { start_drawer_anim(active_tab_ == DockTab::Settings ? DockTab::None : DockTab::Settings, false); });
        vbtn(ui_draw::IconId::Plugins, active_tab_ == DockTab::Plugins, false, [this] { start_drawer_anim(active_tab_ == DockTab::Plugins ? DockTab::None : DockTab::Plugins, false); });
        plugin_draw_cache_.ensure_valid(gpu_.device_generation());
        for (const auto& ptab : plugins_.dock_tabs()) {
            RectF r{ cx - 18.0f, y, 36.0f, 36.0f };
            bool is_act = (active_tab_ == DockTab::PluginTab && active_plugin_tab_id_ == ptab.full_id);
            bool is_hov = r.contains(mouse_dip_.x, mouse_dip_.y);
            ui_draw::draw_button(dc, gpu_, theme_, r, "", nullptr, is_hov, is_act, false, 10.0f, 12.0f);
            if (ptab.on_render_icon) {
                PluginDrawBridge ibridge{ dc, &gpu_, &theme_, &plugin_draw_cache_, r.x, r.y, false };
                OvergridDrawApi iapi = ibridge.build_api(is_hov ? (mouse_dip_.x - r.x) : -10000.0f,
                                                         is_hov ? (mouse_dip_.y - r.y) : -10000.0f, now_seconds());
                call_dock_icon_seh(ptab.on_render_icon, r.w, r.h, is_act ? 1 : 0, is_hov ? 1 : 0, &iapi, ptab.user_data);
                if (ibridge.anim_requested) plugin_drawer_anim_requested_ = true;
            }
            std::string tid = ptab.full_id;
            click_regions_.push_back({ r, [this, tid, is_act] {
                if (is_act) start_drawer_anim(DockTab::None, false);
                else start_drawer_anim(DockTab::PluginTab, false, tid);
            }, "ptab_" + tid });
            y += 42.0f;
        }
        ui_draw::fill_rounded_rect(dc, { cx - 12.0f, y + 2.0f, 24.0f, 1.5f }, 0.75f, theme_.border_subtle);
        y += 12.0f;
        vbtn(ui_draw::IconId::Plus, false, false, [this] { if (cb_.on_add_tile) cb_.on_add_tile(); });
        vbtn(cfg_.dock_bar_auto_hide ? ui_draw::IconId::PinOff : ui_draw::IconId::Pin, cfg_.dock_bar_auto_hide, false, [this] { if (cb_.on_toggle_autohide) cb_.on_toggle_autohide(); });
        vbtn(ui_draw::IconId::Hide, false, false, [this] { if (cb_.on_hide_overlay) cb_.on_hide_overlay(); });
        vbtn(ui_draw::IconId::Power, false, true, [this] { if (cb_.on_exit_app) cb_.on_exit_app(); });
    }

    // --- 2. Seamlessly Fused Expandable Drawer inside the same organic shell ---
    if (dt == DockTab::None || drawer_t_ <= 0.08f || drawer_r.empty()) {
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        return;
    }

    // Subtle hairline separator between pill bar and drawer section
    if (!vertical) {
        float sep_y = (cfg_.dock_bar_edge == DockEdge::Bottom) ? drawer_r.bottom() - 1.0f : drawer_r.y;
        ui_draw::fill_rounded_rect(dc, { shell_r.x + 18.0f, sep_y, shell_r.w - 36.0f, 1.0f }, 0.5f,
                                   theme_.border_subtle.with_alpha(theme_.border_subtle.a * drawer_t_));
    } else {
        float sep_x = (cfg_.dock_bar_edge == DockEdge::Right) ? drawer_r.right() - 1.0f : drawer_r.x;
        ui_draw::fill_rounded_rect(dc, { sep_x, shell_r.y + 18.0f, 1.0f, shell_r.h - 36.0f }, 0.5f,
                                   theme_.border_subtle.with_alpha(theme_.border_subtle.a * drawer_t_));
    }

    // Clip drawer contents cleanly to expanding drawer rect while animating!
    dc->PushAxisAlignedClip(drawer_r.inset(2.0f, 2.0f).d2d(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float px = drawer_r.x + 18.0f;
    float py = drawer_r.y + 12.0f + (1.0f - tab_t_) * 6.0f;
    float pw = drawer_r.w - 36.0f;

    if (dt == DockTab::Board) {
        auto& board = cfg_.active_board();
        ui_draw::draw_text(dc, gpu_, "Доски", { px, py, 160.0f, 20.0f }, 13.0f, theme_.text_primary, FontStyleKey::SemiBold);
        py += 26.0f;

        // Board pills row
        float bx = px;
        for (const auto& b : cfg_.boards) {
            bool act = (b.id == cfg_.active_board_id);
            float bw = std::clamp<float>(static_cast<float>(b.name.size()) * 7.5f + 34.0f, 84.0f, 160.0f);
            if (bx + bw > px + pw) break;
            std::string bid = b.id;
            add_btn({ bx, py, bw, 32.0f }, act ? ("● " + b.name) : b.name, nullptr, act, false,
                    [this, bid] { if (cb_.on_switch_board) cb_.on_switch_board(bid); }, 9.0f, 12.0f);
            bx += bw + 6.0f;
        }
        py += 40.0f;

        // Board actions row
        add_btn({ px, py, 110.0f, 32.0f }, "+ Новая", nullptr, false, false, [this] { if (cb_.on_new_board) cb_.on_new_board(); });
        add_btn({ px + 118.0f, py, 122.0f, 32.0f }, "Переименовать", nullptr, false, false, [this] { if (cb_.on_rename_board) cb_.on_rename_board(); });
        add_btn({ px + 248.0f, py, 112.0f, 32.0f }, "Дублировать", nullptr, false, false, [this] { if (cb_.on_duplicate_board) cb_.on_duplicate_board(); });
        if (cfg_.boards.size() > 1) {
            add_btn({ px + 368.0f, py, 96.0f, 32.0f }, "Удалить", nullptr, false, true, [this] { if (cb_.on_delete_board) cb_.on_delete_board(); });
        }
        py += 46.0f;

        // Grid / Board Mode + Grid Size
        add_btn({ px, py, 175.0f, 34.0f }, board.is_board_mode ? "Режим: Свободная доска" : "Режим: Сетка", nullptr,
                board.is_board_mode, false, [this] { if (cb_.on_toggle_board_mode) cb_.on_toggle_board_mode(); });

        if (!board.is_board_mode) {
            float gx = px + 188.0f;
            ui_draw::draw_text(dc, gpu_, "Сетка:", { gx, py, 48.0f, 34.0f }, 12.0f, theme_.text_secondary);
            gx += 50.0f;
            add_btn({ gx, py + 2.0f, 28.0f, 30.0f }, "-", nullptr, false, false, [this] { pending_cols_ = std::max(1, pending_cols_ - 1); invalidate(); });
            ui_draw::draw_text(dc, gpu_, std::to_string(pending_cols_), { gx + 28.0f, py, 26.0f, 34.0f }, 13.0f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            add_btn({ gx + 54.0f, py + 2.0f, 28.0f, 30.0f }, "+", nullptr, false, false, [this] { pending_cols_ = std::min(10, pending_cols_ + 1); invalidate(); });
            ui_draw::draw_text(dc, gpu_, "×", { gx + 84.0f, py, 16.0f, 34.0f }, 13.0f, theme_.text_muted, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            gx += 102.0f;
            add_btn({ gx, py + 2.0f, 28.0f, 30.0f }, "-", nullptr, false, false, [this] { pending_rows_ = std::max(1, pending_rows_ - 1); invalidate(); });
            ui_draw::draw_text(dc, gpu_, std::to_string(pending_rows_), { gx + 28.0f, py, 26.0f, 34.0f }, 13.0f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            add_btn({ gx + 54.0f, py + 2.0f, 28.0f, 30.0f }, "+", nullptr, false, false, [this] { pending_rows_ = std::min(10, pending_rows_ + 1); invalidate(); });
            add_btn({ gx + 90.0f, py + 2.0f, 92.0f, 30.0f }, "Применить", nullptr, true, false, [this] { if (cb_.on_apply_grid_size) cb_.on_apply_grid_size(pending_cols_, pending_rows_); });
        }
        py += 46.0f;

        // Anchoring + Bring All In Screen + Reset Weights
        ui_draw::IconId i_anc = ui_draw::IconId::Anchor;
        add_btn({ px, py, 196.0f, 34.0f }, board.anchor_to_screen_by_default ? "Энкоринг: ВКЛ" : "Энкоринг: ВЫКЛ", &i_anc,
                board.anchor_to_screen_by_default, false, [this] { if (cb_.on_toggle_anchor_default) cb_.on_toggle_anchor_default(); });
        add_btn({ px + 204.0f, py, 186.0f, 34.0f }, "Вернуть окна в экран", nullptr, false, false, [this] { if (cb_.on_bring_all_in_screen) cb_.on_bring_all_in_screen(); });
        add_btn({ px + 398.0f, py, 160.0f, 34.0f }, "Сброс пропорций", nullptr, false, false, [this] { if (cb_.on_reset_grid_weights) cb_.on_reset_grid_weights(); });
    } else if (dt == DockTab::Settings) {
        // Row 1: Hotkeys
        ui_draw::draw_text(dc, gpu_, "Горячие клавиши", { px, py, 200.0f, 20.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
        py += 24.0f;
        std::string hk1 = (record_target_ == HotkeyRecordTarget::ToggleOverlay) ? "Нажмите клавиши..." : ("Оверлей: " + cfg_.hotkey_display);
        std::string hk2 = (record_target_ == HotkeyRecordTarget::CaptureWindow) ? "Нажмите клавиши..." : ("Захват: " + cfg_.capture_hotkey_display);
        add_btn({ px, py, pw * 0.49f, 32.0f }, hk1, nullptr, record_target_ == HotkeyRecordTarget::ToggleOverlay, false, [this] {
            record_target_ = (record_target_ == HotkeyRecordTarget::ToggleOverlay) ? HotkeyRecordTarget::None : HotkeyRecordTarget::ToggleOverlay;
            if (record_target_ != HotkeyRecordTarget::None) SetForegroundWindow(hwnd_);
            invalidate();
        });
        add_btn({ px + pw * 0.51f, py, pw * 0.49f, 32.0f }, hk2, nullptr, record_target_ == HotkeyRecordTarget::CaptureWindow, false, [this] {
            record_target_ = (record_target_ == HotkeyRecordTarget::CaptureWindow) ? HotkeyRecordTarget::None : HotkeyRecordTarget::CaptureWindow;
            if (record_target_ != HotkeyRecordTarget::None) SetForegroundWindow(hwnd_);
            invalidate();
        });
        py += 40.0f;

        // Row 2: Monitor & Dock Edge
        auto mons = monitors_.monitors();
        std::string mon_label = cur_mon_.label;
        add_btn({ px, py, 200.0f, 30.0f }, "Монитор: " + mon_label, nullptr, false, false, [this, count = static_cast<int>(mons.size())] {
            if (count > 1 && cb_.on_monitor_changed) cb_.on_monitor_changed((cfg_.monitor_index + 1) % count);
        });

        static constexpr const char* kEdges[] = { "Верх", "Низ", "Лево", "Право" };
        float ex = px + 212.0f;
        for (int i = 0; i < 4; ++i) {
            DockEdge e = static_cast<DockEdge>(i);
            add_btn({ ex + i * 74.0f, py, 68.0f, 30.0f }, kEdges[i], nullptr, cfg_.dock_bar_edge == e, false,
                    [this, e] { if (cb_.on_dock_edge_changed) cb_.on_dock_edge_changed(e); }, 8.0f, 11.5f);
        }
        py += 38.0f;

        // Row 3: Checkboxes + Notifications
        RectF chk1{ px, py, 195.0f, 26.0f };
        ui_draw::draw_checkbox(dc, gpu_, theme_, chk1, "Автоскрытие панели", cfg_.dock_bar_auto_hide, chk1.contains(mouse_dip_.x, mouse_dip_.y));
        click_regions_.push_back({ chk1, [this] { if (cb_.on_toggle_autohide) cb_.on_toggle_autohide(); }, "chk_autohide" });

        RectF chk2{ px + 205.0f, py, 140.0f, 26.0f };
        ui_draw::draw_checkbox(dc, gpu_, theme_, chk2, "Точки фона", cfg_.show_backdrop_dots, chk2.contains(mouse_dip_.x, mouse_dip_.y));
        click_regions_.push_back({ chk2, [this] { if (cb_.on_toggle_dots) cb_.on_toggle_dots(!cfg_.show_backdrop_dots); }, "chk_dots" });

        add_btn({ px + 355.0f, py - 2.0f, 95.0f, 28.0f }, "Всегда", nullptr, cfg_.notification_mode == NotificationDisplayMode::Always, false,
                [this] { if (cb_.on_notification_mode_changed) cb_.on_notification_mode_changed(NotificationDisplayMode::Always); }, 8.0f, 11.0f);
        add_btn({ px + 455.0f, py - 2.0f, 110.0f, 28.0f }, "В оверлее", nullptr, cfg_.notification_mode == NotificationDisplayMode::OverlayOnly, false,
                [this] { if (cb_.on_notification_mode_changed) cb_.on_notification_mode_changed(NotificationDisplayMode::OverlayOnly); }, 8.0f, 11.0f);
        add_btn({ px + 570.0f, py - 2.0f, 52.0f, 28.0f }, "Тест", nullptr, false, false,
                [this] { if (cb_.on_test_notification) cb_.on_test_notification(); }, 8.0f, 11.0f);
        py += 32.0f;

        // Row 3b: Drag mode segmented toggle (Live cell drag vs Ghost outline)
        ui_draw::draw_text(dc, gpu_, "Перенос ячейки:", { px, py, 140.0f, 28.0f }, 12.0f, theme_.text_secondary);
        add_btn({ px + 144.0f, py, 180.0f, 28.0f }, "Сразу за курсором", nullptr, cfg_.sync_window_during_drag, false,
                [this] { if (!cfg_.sync_window_during_drag && cb_.on_toggle_sync_window_drag) cb_.on_toggle_sync_window_drag(true); }, 8.0f, 11.5f);
        add_btn({ px + 332.0f, py, 165.0f, 28.0f }, "Ghost (контур)", nullptr, !cfg_.sync_window_during_drag, false,
                [this] { if (cfg_.sync_window_during_drag && cb_.on_toggle_sync_window_drag) cb_.on_toggle_sync_window_drag(false); }, 8.0f, 11.5f);
        py += 34.0f;

        // Row 3c: Cell controls (Gear / Close) visibility mode
        ui_draw::draw_text(dc, gpu_, "Кнопки ячейки:", { px, py, 140.0f, 28.0f }, 12.0f, theme_.text_secondary);
        add_btn({ px + 144.0f, py, 158.0f, 28.0f }, "Alt (под курсором)", nullptr, cfg_.tile_controls_mode == TileControlsDisplayMode::AltHovered, false,
                [this] { if (cfg_.tile_controls_mode != TileControlsDisplayMode::AltHovered && cb_.on_tile_controls_mode_changed) cb_.on_tile_controls_mode_changed(TileControlsDisplayMode::AltHovered); }, 8.0f, 11.5f);
        add_btn({ px + 308.0f, py, 112.0f, 28.0f }, "Alt (все)", nullptr, cfg_.tile_controls_mode == TileControlsDisplayMode::AltAll, false,
                [this] { if (cfg_.tile_controls_mode != TileControlsDisplayMode::AltAll && cb_.on_tile_controls_mode_changed) cb_.on_tile_controls_mode_changed(TileControlsDisplayMode::AltAll); }, 8.0f, 11.5f);
        add_btn({ px + 426.0f, py, 104.0f, 28.0f }, "Всегда", nullptr, cfg_.tile_controls_mode == TileControlsDisplayMode::Always, false,
                [this] { if (cfg_.tile_controls_mode != TileControlsDisplayMode::Always && cb_.on_tile_controls_mode_changed) cb_.on_tile_controls_mode_changed(TileControlsDisplayMode::Always); }, 8.0f, 11.5f);
        py += 34.0f;

        // Row 4: Global Hidden Opacity Slider
        ui_draw::draw_text(dc, gpu_, "Общая прозрачность в скрытом режиме:", { px, py, 270.0f, 24.0f }, 12.0f, theme_.text_secondary);
        RectF g_slider{ px + 275.0f, py, pw - 330.0f, 24.0f };
        ui_draw::draw_slider(dc, theme_, g_slider, cfg_.hidden_opacity / 100.0f, g_slider.contains(mouse_dip_.x, mouse_dip_.y));
        slider_regions_.push_back({ g_slider, "" });
        ui_draw::draw_text(dc, gpu_, std::to_string(cfg_.hidden_opacity) + "%", { g_slider.right() + 6.0f, py, 46.0f, 24.0f },
                           12.0f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
        py += 34.0f;

        // Row 5: Per-tile visibility & opacity list
        ui_draw::draw_text(dc, gpu_, "Видимость окон и виджетов в скрытом режиме:", { px, py, 360.0f, 20.0f }, 12.0f, theme_.text_primary, FontStyleKey::SemiBold);
        py += 24.0f;

        const auto& tiles = cfg_.active_board().tiles;
        if (tiles.empty()) {
            ui_draw::draw_text(dc, gpu_, "На текущей доске пока нет окон или виджетов.", { px, py + 12.0f, pw, 24.0f },
                               12.0f, theme_.text_muted, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            int max_rows = std::max(1, static_cast<int>((drawer_r.bottom() - py - 24.0f) / 34.0f));
            per_tile_scroll_ = std::clamp(per_tile_scroll_, 0, std::max(0, static_cast<int>(tiles.size()) - max_rows));
            for (int i = per_tile_scroll_; i < static_cast<int>(tiles.size()) && (i - per_tile_scroll_) < max_rows; ++i) {
                const auto& t = tiles[i];
                RectF row_r{ px, py, pw, 30.0f };
                ui_draw::fill_rounded_rect(dc, row_r, 8.0f, theme_.surface_card);

                RectF ckr{ row_r.x + 8.0f, row_r.y + 2.0f, 230.0f, 26.0f };
                std::string label = t.title.empty() ? grid_layout::tile_kind_to_string(t.kind) : t.title;
                ui_draw::draw_checkbox(dc, gpu_, theme_, ckr, label, t.visible_when_hidden, ckr.contains(mouse_dip_.x, mouse_dip_.y));
                std::string tid = t.id;
                bool cur_vis = t.visible_when_hidden;
                std::optional<int> cur_op = t.hidden_opacity_override;
                click_regions_.push_back({ ckr, [this, tid, cur_vis, cur_op] {
                    if (cb_.on_tile_visibility_changed) cb_.on_tile_visibility_changed(tid, !cur_vis, cur_op);
                }, "tvis_" + tid });

                int eff_op = t.hidden_opacity_override.value_or(cfg_.hidden_opacity);
                RectF tsl{ row_r.x + 248.0f, row_r.y + 3.0f, row_r.w - 314.0f, 24.0f };
                ui_draw::draw_slider(dc, theme_, tsl, eff_op / 100.0f, tsl.contains(mouse_dip_.x, mouse_dip_.y), !t.visible_when_hidden);
                if (t.visible_when_hidden) slider_regions_.push_back({ tsl, tid });

                std::string val_s = !t.visible_when_hidden ? "Скрыто" : (std::to_string(eff_op) + "%");
                ui_draw::draw_text(dc, gpu_, val_s, { tsl.right() + 6.0f, row_r.y, 54.0f, 30.0f },
                                   11.5f, theme_.text_secondary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
                py += 34.0f;
            }
        }

        if (!status_hint_.empty()) {
            ui_draw::draw_text(dc, gpu_, status_hint_, { px, drawer_r.bottom() - 22.0f, pw, 18.0f }, 11.0f, theme_.warning);
        }
    } else if (dt == DockTab::Plugins) {
        int active_n = plugins_.active_count();
        int total_n = static_cast<int>(plugins_.plugins().size());
        std::string title = "Плагины (активно " + std::to_string(active_n) + " из " + std::to_string(total_n) + ")";
        ui_draw::draw_text(dc, gpu_, title, { px, py, pw, 24.0f }, 14.0f, theme_.text_primary, FontStyleKey::SemiBold);
        py += 30.0f;

        ui_draw::draw_text(dc, gpu_,
            "Нативная система плагинов v3: Zero-Code темы (theme.json) и нативные C ABI DLL с горячей загрузкой, приоритетами и Circuit Breaker.",
            { px, py, pw, 40.0f }, 12.0f, theme_.text_secondary, FontStyleKey::Regular,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        py += 54.0f;

        ui_draw::IconId i_pl = ui_draw::IconId::Plugins;
        add_btn({ px, py, 230.0f, 38.0f }, "Открыть менеджер плагинов", &i_pl, true, false,
                [this] { if (cb_.on_open_plugin_manager) cb_.on_open_plugin_manager(); });
        add_btn({ px + 242.0f, py, 200.0f, 38.0f }, "Сбросить все плагины", nullptr, false, true,
                [this] { if (cb_.on_reset_all_plugins) cb_.on_reset_all_plugins(); });
    } else if (dt == DockTab::PluginTab) {
        const std::string& pid = (active_tab_ == DockTab::PluginTab) ? active_plugin_tab_id_ : rendered_plugin_tab_id_;
        if (const auto* pt = plugins_.find_dock_tab(pid); pt && pt->on_render_drawer) {
            RectF content_r{ drawer_r.x + 10.0f, drawer_r.y + 8.0f + (1.0f - tab_t_) * 6.0f,
                             std::max(1.0f, drawer_r.w - 20.0f), std::max(1.0f, drawer_r.h - 16.0f) };
            plugin_drawer_rect_ = content_r;
            plugin_draw_cache_.ensure_valid(gpu_.device_generation());
            PluginDrawBridge dbridge{ dc, &gpu_, &theme_, &plugin_draw_cache_, content_r.x, content_r.y, false };
            float lx = (mouse_dip_.x > -5000.0f) ? (mouse_dip_.x - content_r.x) : -10000.0f;
            float ly = (mouse_dip_.y > -5000.0f) ? (mouse_dip_.y - content_r.y) : -10000.0f;
            OvergridDrawApi dapi = dbridge.build_api(lx, ly, now_seconds());
            call_dock_drawer_seh(pt->on_render_drawer, content_r.w, content_r.h, &dapi, pt->user_data);
            if (dbridge.anim_requested) plugin_drawer_anim_requested_ = true;
        }
    }

    dc->PopAxisAlignedClip();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

int DockBarWindow::hit_test_hover_key(PointF pt) const {
    if (pt.x < -500.0f) return -1;
    for (size_t i = 0; i < slider_regions_.size(); ++i) {
        if (slider_regions_[i].rect.contains(pt.x, pt.y)) return 10000 + static_cast<int>(i);
    }
    for (size_t i = 0; i < click_regions_.size(); ++i) {
        if (click_regions_[i].rect.contains(pt.x, pt.y)) return static_cast<int>(i);
    }
    return -1;
}

void DockBarWindow::handle_hotkey_keydown(WPARAM vk) {
    if (record_target_ == HotkeyRecordTarget::None) return;
    if (vk == VK_ESCAPE) {
        cancel_hotkey_recording();
        return;
    }
    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
        vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
        vk == VK_LWIN || vk == VK_RWIN) {
        return;
    }

    uint32_t mods = 0;
    std::string disp;
    if (GetKeyState(VK_CONTROL) & 0x8000) { mods |= MOD_CONTROL; disp += "Ctrl + "; }
    if (GetKeyState(VK_MENU) & 0x8000)    { mods |= MOD_ALT;     disp += "Alt + "; }
    if (GetKeyState(VK_SHIFT) & 0x8000)   { mods |= MOD_SHIFT;   disp += "Shift + "; }
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) { mods |= MOD_WIN; disp += "Win + "; }

    bool is_fn = (vk >= VK_F1 && vk <= VK_F24);
    if (mods == 0 && !is_fn) {
        status_hint_ = "Добавьте Ctrl, Alt или Shift (или F1-F12)";
        invalidate();
        return;
    }

    disp += vk_to_key_name(static_cast<uint32_t>(vk));
    auto target = record_target_;
    record_target_ = HotkeyRecordTarget::None;
    status_hint_.clear();
    if (cb_.on_hotkey_recorded) cb_.on_hotkey_recorded(target, mods, static_cast<uint32_t>(vk), disp);
    invalidate();
}

LRESULT DockBarWindow::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case kMsgEdgeReveal: {
            handled = true;
            reveal_auto_hidden();
            return 0;
        }
        case kMsgEdgeArmHide: {
            handled = true;
            schedule_auto_hide_check();
            return 0;
        }
        case kMsgEdgeCancelHide: {
            handled = true;
            cancel_auto_hide_check();
            return 0;
        }
        case WM_MOUSEMOVE: {
            handled = true;
            cancel_auto_hide_check();
            if (!tracking_mouse_) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd_, 0 };
                TrackMouseEvent(&tme);
                tracking_mouse_ = true;
            }
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (dragging_slider_) {
                for (const auto& sl : slider_regions_) {
                    if (sl.tile_id == dragging_slider_tile_) {
                        float t = std::clamp((mouse_dip_.x - (sl.rect.x + 8.0f)) / std::max(4.0f, sl.rect.w - 16.0f), 0.0f, 1.0f);
                        int val = static_cast<int>(std::lround(t * 100.0f));
                        if (sl.tile_id.empty()) {
                            if (cb_.on_global_opacity_changed) cb_.on_global_opacity_changed(val);
                        } else if (cb_.on_tile_visibility_changed) {
                            cb_.on_tile_visibility_changed(sl.tile_id, true, val);
                        }
                        break;
                    }
                }
                invalidate();
                return 0;
            }
            int hk = hit_test_hover_key(mouse_dip_);
            if (hk != last_hover_key_ || (active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(mouse_dip_.x, mouse_dip_.y))) {
                last_hover_key_ = hk;
                invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            handled = true;
            tracking_mouse_ = false;
            mouse_dip_ = { -10000, -10000 };
            if (last_hover_key_ != -1 || active_tab_ == DockTab::PluginTab) {
                last_hover_key_ = -1;
                invalidate();
            }
            schedule_auto_hide_check();
            return 0;
        }
        case WM_TIMER: {
            if (wparam == kAutoHideTimerId) {
                handled = true;
                cancel_auto_hide_check();
                if (cfg_.dock_bar_auto_hide && auto_revealed_ &&
                    record_target_ == HotkeyRecordTarget::None && !dragging_slider_ &&
                    (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
                    POINT cur{};
                    GetCursorPos(&cur);
                    int halo = static_cast<int>(std::lround(16.0f * dpi_scale_));
                    if (!contains_screen_point_halo(cur.x, cur.y, halo) && !is_at_screen_edge(cur.x, cur.y)) {
                        auto_revealed_ = false;
                        active_tab_ = DockTab::None;
                        start_drawer_anim(DockTab::None, false);
                        start_reveal_anim(false, false);
                        if (cb_.on_visibility_changed) cb_.on_visibility_changed(false);
                    }
                }
                return 0;
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            for (const auto& sl : slider_regions_) {
                if (sl.rect.contains(mouse_dip_.x, mouse_dip_.y)) {
                    dragging_slider_ = true;
                    dragging_slider_tile_ = sl.tile_id;
                    SetCapture(hwnd_);
                    float t = std::clamp((mouse_dip_.x - (sl.rect.x + 8.0f)) / std::max(4.0f, sl.rect.w - 16.0f), 0.0f, 1.0f);
                    int val = static_cast<int>(std::lround(t * 100.0f));
                    if (sl.tile_id.empty()) {
                        if (cb_.on_global_opacity_changed) cb_.on_global_opacity_changed(val);
                    } else if (cb_.on_tile_visibility_changed) {
                        cb_.on_tile_visibility_changed(sl.tile_id, true, val);
                    }
                    invalidate();
                    return 0;
                }
            }
            // Forward clicks inside an open plugin drawer tab
            if (active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                if (const auto* pt = plugins_.find_dock_tab(active_plugin_tab_id_); pt && pt->on_click_drawer) {
                    if (call_dock_click_seh(pt->on_click_drawer,
                                            mouse_dip_.x - plugin_drawer_rect_.x,
                                            mouse_dip_.y - plugin_drawer_rect_.y,
                                            plugin_drawer_rect_.w, plugin_drawer_rect_.h, pt->user_data)) {
                        invalidate();
                        return 0;
                    }
                }
            }
            // Copy regions before invoking since click can trigger re-render
            auto regions = click_regions_;
            for (const auto& r : regions) {
                if (r.rect.contains(mouse_dip_.x, mouse_dip_.y)) {
                    if (r.on_click) r.on_click();
                    invalidate();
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
                dragging_slider_tile_.clear();
                if (GetCapture() == hwnd_) ReleaseCapture();
                return 0;
            }
            break;
        }
        case WM_MOUSEWHEEL: {
            if (active_tab_ == DockTab::Settings) {
                handled = true;
                int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                per_tile_scroll_ = std::max(0, per_tile_scroll_ + (delta > 0 ? -1 : 1));
                invalidate();
                return 0;
            }
            break;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (record_target_ != HotkeyRecordTarget::None) {
                handled = true;
                handle_hotkey_keydown(wparam);
                return 0;
            }
            if (wparam == VK_ESCAPE && active_tab_ != DockTab::None) {
                handled = true;
                close_drawer();
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
