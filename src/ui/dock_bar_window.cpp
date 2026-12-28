#include "ui/dock_bar_window.hpp"
#include "core/crash_guard.hpp"
#include "core/version.hpp"
#include "render/ui_draw.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace overgrid {

namespace {
constexpr const wchar_t* kEdgeTriggerClass = L"OvergridNativeEdgeTrigger";

bool call_dock_icon_seh(OvergridDockIconRenderFn fn, float w, float h, int act, int hov,
                        const OvergridDrawApi* api, void* ud, DWORD* exc_code_out) {
    __try {
        fn(w, h, act, hov, api, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_dock_drawer_seh(OvergridDockDrawerRenderFn fn, float w, float h,
                          const OvergridDrawApi* api, void* ud, DWORD* exc_code_out) {
    __try {
        fn(w, h, api, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_dock_click_seh(OvergridDockDrawerClickFn fn, float lx, float ly, float w, float h,
                         void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(lx, ly, w, h, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_dock_pointer_seh(OvergridDockPointerFn fn, const OvergridPointerEvent* ev,
                           void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(ev, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_dock_wheel_seh(OvergridDockWheelFn fn, float lx, float ly, float dx, float dy,
                         uint32_t mods, void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(lx, ly, dx, dy, mods, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_dock_key_seh(OvergridDockKeyFn fn, const OvergridKeyEvent* ev,
                       void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(ev, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

uint32_t dock_current_modifiers() {
    uint32_t m = OVERGRID_MOD_NONE;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) m |= OVERGRID_MOD_SHIFT;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) m |= OVERGRID_MOD_CTRL;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0) m |= OVERGRID_MOD_ALT;
    if ((GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0) m |= OVERGRID_MOD_WIN;
    return m;
}

uint32_t dock_buttons_mask(WPARAM wparam) {
    uint32_t mask = 0;
    if (wparam & MK_LBUTTON)  mask |= (1u << OVERGRID_BTN_LEFT);
    if (wparam & MK_RBUTTON)  mask |= (1u << OVERGRID_BTN_RIGHT);
    if (wparam & MK_MBUTTON)  mask |= (1u << OVERGRID_BTN_MIDDLE);
    if (wparam & MK_XBUTTON1) mask |= (1u << OVERGRID_BTN_X1);
    if (wparam & MK_XBUTTON2) mask |= (1u << OVERGRID_BTN_X2);
    return mask;
}

bool call_simple_action_seh(OvergridSimpleActionFn fn, void* ud, DWORD* exc_code_out) {
    __try {
        fn(ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

std::string format_dock_seh_reason(const char* what, DWORD code) {
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "Сбой в %s (0x%08lX)", what, static_cast<unsigned long>(code));
    return buf;
}

std::string vk_to_key_name(uint32_t vk) {
    if (vk == VK_SPACE) return "Space";
    if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) return "Alt";
    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) return "Ctrl";
    if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) return "Shift";
    if (vk == VK_LWIN || vk == VK_RWIN) return "Win";
    if (vk == VK_CAPITAL) return "CapsLock";
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, static_cast<char>(vk));
    if (vk == VK_TAB) return "Tab";
    if (vk == VK_RETURN) return "Enter";
    if (vk == VK_BACK) return "Backspace";
    if (vk == VK_OEM_3) return "`";
    wchar_t name[64]{};
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 64) > 0) {
        return wide_to_utf8(name);
    }
    return "Key" + std::to_string(vk);
}

std::wstring to_lower_wide(std::wstring s) {
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

bool contains_ci_utf8(std::string_view haystack_utf8, const std::wstring& needle_lower) {
    if (needle_lower.empty()) return true;
    std::wstring h = to_lower_wide(utf8_to_wide(haystack_utf8));
    return h.find(needle_lower) != std::wstring::npos;
}
} // namespace

DockBarWindow::DockBarWindow(GpuContext& gpu, OverlayConfig& cfg, MonitorCache& monitors,
                             ThemePalette& theme, PluginManager& plugins, Callbacks cb)
    : DCompWindow(gpu), cfg_(cfg), monitors_(monitors), theme_(theme), plugins_(plugins), cb_(std::move(cb)) {
    pending_cols_ = cfg_.active_board().grid_columns;
    pending_rows_ = cfg_.active_board().grid_rows;
    auto_revealed_ = !cfg_.dock_bar_auto_hide;
    reveal_anim_.snap(auto_revealed_ ? 1.0f : 0.0f);
    drawer_anim_.snap(0.0f);
}

DockBarWindow::~DockBarWindow() {
    if (edge_trigger_hwnd_) {
        DestroyWindow(edge_trigger_hwnd_);
        edge_trigger_hwnd_ = nullptr;
    }
}

bool DockBarWindow::create(HINSTANCE hinst) {
    create_edge_trigger(hinst);
    bool ok = create_window(
        hinst,
        L"OvergridNativeDockBar",
        L"Overgrid DockBar",
        WS_POPUP,
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        0, 0, 560, 62);
    if (ok) {
        // Keep DockBar strictly in Layer 2 (below Popups / Context Menus / Plugin Popups)
        // even when clicked/activated for hotkey recording or search typing.
        set_lock_external_zorder(true);
    }
    return ok;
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
    if (msg == WM_WINDOWPOSCHANGING && self && !self->is_host_zorder_unlocked() && lparam) {
        auto* wp = reinterpret_cast<WINDOWPOS*>(lparam);
        wp->flags |= SWP_NOZORDER;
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
    SetWindowPos(edge_trigger_hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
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

void DockBarWindow::sync_cursor_dip() {
    if (!hwnd_ || !IsWindowVisible(hwnd_)) return;
    POINT cur{};
    if (GetCursorPos(&cur) && ScreenToClient(hwnd_, &cur)) {
        mouse_dip_ = { static_cast<float>(cur.x) / dpi_scale_,
                       static_cast<float>(cur.y) / dpi_scale_ };
    }
}

void DockBarWindow::start_reveal_anim(bool target_visible, bool immediate) {
    float target = target_visible ? 1.0f : 0.0f;
    if (immediate) {
        reveal_anim_.snap(target);
    } else {
        reveal_anim_.animate_to(target, target_visible ? 22.0f : 26.0f, now_seconds());
        if (!reveal_anim_.active && !auto_revealed_ && cfg_.dock_bar_auto_hide) {
            hide();
            update_edge_trigger_bounds();
            if (cb_.on_visibility_changed) cb_.on_visibility_changed(false);
        }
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
        if (target_tab == DockTab::Settings && prev_tab != DockTab::Settings) {
            settings_page_ = SettingsPage::Main;
            search_focused_ = false;
            hotkey_search_.clear();
            hotkey_scroll_ = 0;
        }
        if (target_tab != DockTab::Settings) {
            cancel_hotkey_recording();
            search_focused_ = false;
        }
    } else {
        cancel_hotkey_recording();
        search_focused_ = false;
    }

    bool opening_or_open = (target_tab != DockTab::None);
    float target = opening_or_open ? 1.0f : 0.0f;

    if (immediate) {
        drawer_anim_.snap(target);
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
        drawer_anim_.animate_to(target, opening_or_open ? 23.0f : 26.0f, now_seconds());
        if (!drawer_anim_.active && !opening_or_open) {
            rendered_tab_ = DockTab::None;
            rendered_plugin_tab_id_.clear();
        }
    }

    // Ensure window bounds are large enough before expanding, or shrink when immediately closed
    int x, y, w, h;
    compute_window_rect(x, y, w, h);
    if (is_visible()) {
        bool size_changed = (w != phys_w_ || h != phys_h_);
        set_bounds(x, y, w, h, cur_mon_.dpi_scale, nullptr);
        if (size_changed && overlay_open_) {
            sync_cursor_dip();
            if (!rendering_) render_if_needed(true);
        }
    }
    invalidate();
    if (cb_.on_visibility_changed) cb_.on_visibility_changed(auto_revealed_);
}

bool DockBarWindow::tick(double now_sec) {
    bool any = false;

    if (reveal_anim_.active) {
        bool still = reveal_anim_.tick(now_sec);
        if (still) {
            any = true;
        } else if (!auto_revealed_ && cfg_.dock_bar_auto_hide) {
            hide();
            update_edge_trigger_bounds();
            if (cb_.on_visibility_changed) cb_.on_visibility_changed(false);
        }
        invalidate();
    }

    if (drawer_anim_.active) {
        bool still = drawer_anim_.tick(now_sec);
        if (still) {
            any = true;
        } else if (active_tab_ == DockTab::None) {
            rendered_tab_ = DockTab::None;
            rendered_plugin_tab_id_.clear();
            // Shrink window back tightly to pill size once drawer finishes collapsing
            int x, y, w, h;
            compute_window_rect(x, y, w, h);
            if (is_visible()) {
                bool size_changed = (w != phys_w_ || h != phys_h_);
                set_bounds(x, y, w, h, cur_mon_.dpi_scale, nullptr);
                if (size_changed && overlay_open_) {
                    sync_cursor_dip();
                    if (!rendering_) render_if_needed(true);
                }
            }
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
    set_bounds(x, y, w, h, cur_mon_.dpi_scale, nullptr);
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

void DockBarWindow::set_settings_page(SettingsPage page) {
    if (settings_page_ == page) return;
    cancel_hotkey_recording();
    search_focused_ = false;
    if (page != SettingsPage::Hotkeys) {
        hotkey_search_.clear();
        hotkey_scroll_ = 0;
    }
    settings_page_ = page;
    tab_anim_active_ = true;
    tab_anim_start_ = now_seconds();
    tab_t_ = 0.0f;

    int x, y, w, h;
    compute_window_rect(x, y, w, h);
    if (is_visible()) {
        bool size_changed = (w != phys_w_ || h != phys_h_);
        set_bounds(x, y, w, h, cur_mon_.dpi_scale, nullptr);
        if (size_changed && overlay_open_) {
            sync_cursor_dip();
            if (!rendering_) render_if_needed(true);
        }
    }
    invalidate();
}

float DockBarWindow::settings_drawer_height() const {
    switch (settings_page_) {
        case SettingsPage::Main:       return 320.0f;
        case SettingsPage::Hotkeys:    return 396.0f;
        case SettingsPage::Toggles:    return 262.0f;
        case SettingsPage::Appearance: return 296.0f;
    }
    return 320.0f;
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
    bool busy = (record_target_ != HotkeyRecordTarget::None) || search_focused_ || dragging_slider_ || ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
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

    bool has_drawer = (active_tab_ != DockTab::None || rendered_tab_ != DockTab::None || drawer_anim_.value > 0.01f);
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
            drawer_h = dt == DockTab::Settings ? settings_drawer_height() : (dt == DockTab::Board ? 276.0f : 196.0f);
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
        if (!reveal_anim_.active) {
            hide();
            update_edge_trigger_bounds();
        }
        return;
    }

    set_bounds(x, y, w, h, cur_mon_.dpi_scale, nullptr);
    show(false);
    if (!was_open && !cfg_.dock_bar_auto_hide) {
        reveal_anim_.snap(0.0f);
        start_reveal_anim(true, false);
    } else if (!reveal_anim_.active) {
        reveal_anim_.snap(1.0f);
    }
    update_edge_trigger_bounds();
    invalidate();
}

void DockBarWindow::close_drawer() {
    plugin_drawer_focused_ = false;
    if (active_tab_ == DockTab::None) return;
    start_drawer_anim(DockTab::None, false);
}

void DockBarWindow::close_plugin_tab_if_owned_by(const std::string& plugin_id) {
    std::string prefix = plugin_id + ":";
    if ((active_tab_ == DockTab::PluginTab && active_plugin_tab_id_.rfind(prefix, 0) == 0) ||
        (rendered_tab_ == DockTab::PluginTab && rendered_plugin_tab_id_.rfind(prefix, 0) == 0)) {
        plugin_drawer_focused_ = false;
        start_drawer_anim(DockTab::None, true);
    }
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

void DockBarWindow::on_render(ID2D1DeviceContext* dc, float W, float H) {
    click_regions_.clear();
    slider_regions_.clear();

    float reveal_t = reveal_anim_.value;
    float drawer_t = drawer_anim_.value;
    if (reveal_t <= 0.005f) {
        last_slide_dx_ = 0.0f;
        last_slide_dy_ = 0.0f;
        return;
    }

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
            target_dh = dt == DockTab::Settings ? settings_drawer_height() : (dt == DockTab::Board ? 276.0f : 196.0f);
        }
    }
    plugin_drawer_rect_ = {};
    plugin_drawer_anim_requested_ = false;

    float cur_dw = target_dw * drawer_t;
    float cur_dh = target_dh * drawer_t;

    float shell_w = vertical ? (pill_w + cur_dw) : lerp(pill_w, std::max(pill_w, target_dw), drawer_t);
    float shell_h = vertical ? lerp(pill_h, std::max(pill_h, target_dh), drawer_t) : (pill_h + cur_dh);

    // Organic slide-out directly from behind the screen bezel!
    float slide_dx = 0.0f, slide_dy = 0.0f;
    float inv = 1.0f - reveal_t;
    switch (cfg_.dock_bar_edge) {
        case DockEdge::Top:    slide_dy = -(shell_h + 6.0f) * inv; break;
        case DockEdge::Bottom: slide_dy =  (shell_h + 6.0f) * inv; break;
        case DockEdge::Left:   slide_dx = -(shell_w + 6.0f) * inv; break;
        case DockEdge::Right:  slide_dx =  (shell_w + 6.0f) * inv; break;
    }
    last_slide_dx_ = slide_dx;
    last_slide_dy_ = slide_dy;
    PointF local_mouse{ mouse_dip_.x - slide_dx, mouse_dip_.y - slide_dy };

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
    float vis_alpha = std::clamp(reveal_t * 1.15f, 0.0f, 1.0f);
    ui_draw::draw_edge_fused_shell(
        dc, gpu_, shell_r, static_cast<int>(cfg_.dock_bar_edge),
        24.0f, kEarR,
        theme_.surface_base.with_alpha(theme_.surface_base.a * vis_alpha),
        theme_.border_subtle.with_alpha(theme_.border_subtle.a * vis_alpha));

    bool register_clicks = true;
    auto add_btn = [&](RectF r, std::string_view label, ui_draw::IconId* icon, bool active, bool danger,
                       std::function<void()> fn, float radius = 10.0f, float fsz = 12.0f) {
        bool hov = register_clicks && r.contains(local_mouse.x, local_mouse.y);
        ui_draw::draw_button(dc, gpu_, theme_, r, label, icon, hov, active, danger, radius, fsz);
        if (register_clicks) {
            click_regions_.push_back({ r, std::move(fn), "" });
        }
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
        std::vector<std::pair<std::string, DWORD>> faulted_icon_plugins;
        for (const auto& ptab : plugins_.dock_tabs()) {
            RectF r{ x, cy - 18.0f, 40.0f, 36.0f };
            bool is_act = (active_tab_ == DockTab::PluginTab && active_plugin_tab_id_ == ptab.full_id);
            bool is_hov = r.contains(mouse_dip_.x, mouse_dip_.y);
            ui_draw::draw_button(dc, gpu_, theme_, r, "", nullptr, is_hov, is_act, false, 10.0f, 12.0f);
            if (ptab.on_render_icon) {
                PluginDrawBridge ibridge{ dc, &gpu_, &theme_, &plugin_draw_cache_, r.x, r.y, false };
                OvergridDrawApi iapi = ibridge.build_api(is_hov ? (mouse_dip_.x - r.x) : -10000.0f,
                                                         is_hov ? (mouse_dip_.y - r.y) : -10000.0f, now_seconds());
                DWORD exc_code = 0;
                bool ok = true;
                {
                    crash_guard::PluginCallScope scope(ptab.plugin_id.c_str());
                    ok = call_dock_icon_seh(ptab.on_render_icon, r.w, r.h, is_act ? 1 : 0, is_hov ? 1 : 0, &iapi, ptab.user_data, &exc_code);
                }
                if (!ok) faulted_icon_plugins.emplace_back(ptab.plugin_id, exc_code);
                if (ibridge.anim_requested) plugin_drawer_anim_requested_ = true;
            }
            std::string tid = ptab.full_id;
            click_regions_.push_back({ r, [this, tid] {
                bool act_now = (active_tab_ == DockTab::PluginTab && active_plugin_tab_id_ == tid);
                if (act_now) start_drawer_anim(DockTab::None, false);
                else start_drawer_anim(DockTab::PluginTab, false, tid);
            }, "ptab_" + tid });
            x += 45.0f;
        }
        for (const auto& [fpid, fcode] : faulted_icon_plugins) {
            plugins_.report_runtime_fault(fpid, format_dock_seh_reason("отрисовке иконки панели", fcode));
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
                std::string bpid = badge.plugin_id;
                click_regions_.push_back({ pr, [this, fn, ud, bpid] {
                    DWORD exc_code = 0;
                    bool ok = true;
                    {
                        crash_guard::PluginCallScope scope(bpid.c_str());
                        ok = call_simple_action_seh(fn, ud, &exc_code);
                    }
                    if (!ok) {
                        plugins_.report_runtime_fault(bpid, format_dock_seh_reason("клике по бейджу панели", exc_code));
                    }
                }, "pbadge" });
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
        std::vector<std::pair<std::string, DWORD>> faulted_vicon_plugins;
        for (const auto& ptab : plugins_.dock_tabs()) {
            RectF r{ cx - 18.0f, y, 36.0f, 36.0f };
            bool is_act = (active_tab_ == DockTab::PluginTab && active_plugin_tab_id_ == ptab.full_id);
            bool is_hov = r.contains(mouse_dip_.x, mouse_dip_.y);
            ui_draw::draw_button(dc, gpu_, theme_, r, "", nullptr, is_hov, is_act, false, 10.0f, 12.0f);
            if (ptab.on_render_icon) {
                PluginDrawBridge ibridge{ dc, &gpu_, &theme_, &plugin_draw_cache_, r.x, r.y, false };
                OvergridDrawApi iapi = ibridge.build_api(is_hov ? (mouse_dip_.x - r.x) : -10000.0f,
                                                         is_hov ? (mouse_dip_.y - r.y) : -10000.0f, now_seconds());
                DWORD exc_code = 0;
                bool ok = true;
                {
                    crash_guard::PluginCallScope scope(ptab.plugin_id.c_str());
                    ok = call_dock_icon_seh(ptab.on_render_icon, r.w, r.h, is_act ? 1 : 0, is_hov ? 1 : 0, &iapi, ptab.user_data, &exc_code);
                }
                if (!ok) faulted_vicon_plugins.emplace_back(ptab.plugin_id, exc_code);
                if (ibridge.anim_requested) plugin_drawer_anim_requested_ = true;
            }
            std::string tid = ptab.full_id;
            click_regions_.push_back({ r, [this, tid] {
                bool act_now = (active_tab_ == DockTab::PluginTab && active_plugin_tab_id_ == tid);
                if (act_now) start_drawer_anim(DockTab::None, false);
                else start_drawer_anim(DockTab::PluginTab, false, tid);
            }, "ptab_" + tid });
            y += 42.0f;
        }
        for (const auto& [fpid, fcode] : faulted_vicon_plugins) {
            plugins_.report_runtime_fault(fpid, format_dock_seh_reason("отрисовке иконки панели", fcode));
        }
        ui_draw::fill_rounded_rect(dc, { cx - 12.0f, y + 2.0f, 24.0f, 1.5f }, 0.75f, theme_.border_subtle);
        y += 12.0f;
        vbtn(ui_draw::IconId::Plus, false, false, [this] { if (cb_.on_add_tile) cb_.on_add_tile(); });
        vbtn(cfg_.dock_bar_auto_hide ? ui_draw::IconId::PinOff : ui_draw::IconId::Pin, cfg_.dock_bar_auto_hide, false, [this] { if (cb_.on_toggle_autohide) cb_.on_toggle_autohide(); });
        vbtn(ui_draw::IconId::Hide, false, false, [this] { if (cb_.on_hide_overlay) cb_.on_hide_overlay(); });
        vbtn(ui_draw::IconId::Power, false, true, [this] { if (cb_.on_exit_app) cb_.on_exit_app(); });
    }

    // --- 2. Seamlessly Fused Expandable Drawer inside the same organic shell ---
    if (dt == DockTab::None || drawer_t <= 0.08f || drawer_r.empty()) {
        if (plugin_drawer_anim_requested_ && cb_.on_anim_needed) {
            cb_.on_anim_needed();
        }
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        return;
    }

    // Drawer interior controls are clickable while open or opening, but non-interactive while collapsing
    register_clicks = (active_tab_ != DockTab::None);

    // Subtle hairline separator between pill bar and drawer section
    if (!vertical) {
        float sep_y = (cfg_.dock_bar_edge == DockEdge::Bottom) ? drawer_r.bottom() - 1.0f : drawer_r.y;
        ui_draw::fill_rounded_rect(dc, { shell_r.x + 18.0f, sep_y, shell_r.w - 36.0f, 1.0f }, 0.5f,
                                   theme_.border_subtle.with_alpha(theme_.border_subtle.a * drawer_t));
    } else {
        float sep_x = (cfg_.dock_bar_edge == DockEdge::Right) ? drawer_r.right() - 1.0f : drawer_r.x;
        ui_draw::fill_rounded_rect(dc, { sep_x, shell_r.y + 18.0f, 1.0f, shell_r.h - 36.0f }, 0.5f,
                                   theme_.border_subtle.with_alpha(theme_.border_subtle.a * drawer_t));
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
        search_input_rect_ = {};

        auto draw_subpage_header = [&](std::string_view title, std::string_view subtitle) {
            ui_draw::IconId i_back = ui_draw::IconId::ArrowLeft;
            add_btn({ px, py, 82.0f, 28.0f }, "Назад", &i_back, false, false, [this] {
                set_settings_page(SettingsPage::Main);
            }, 8.0f, 11.5f);
            ui_draw::draw_text(dc, gpu_, title, { px + 92.0f, py - 1.0f, pw - 92.0f, 22.0f },
                               14.0f, theme_.text_primary, FontStyleKey::SemiBold);
            if (!subtitle.empty()) {
                ui_draw::draw_text(dc, gpu_, subtitle, { px + 92.0f, py + 17.0f, pw - 92.0f, 16.0f },
                                   11.0f, theme_.text_secondary);
                py += 40.0f;
            } else {
                py += 34.0f;
            }
        };

        if (settings_page_ == SettingsPage::Main) {
            // Compact top category navigation buttons
            float gap = 8.0f;
            float btn_w = (pw - gap * 2.0f) / 3.0f;
            ui_draw::IconId i_hk = ui_draw::IconId::Keyboard;
            ui_draw::IconId i_tg = ui_draw::IconId::Sliders;
            ui_draw::IconId i_ap = ui_draw::IconId::Appearance;

            add_btn({ px, py, btn_w, 34.0f }, "Горячие клавиши", &i_hk, false, false, [this] {
                set_settings_page(SettingsPage::Hotkeys);
            }, 9.0f, 12.0f);
            add_btn({ px + btn_w + gap, py, btn_w, 34.0f }, "Переключатели", &i_tg, false, false, [this] {
                set_settings_page(SettingsPage::Toggles);
            }, 9.0f, 12.0f);
            add_btn({ px + (btn_w + gap) * 2.0f, py, btn_w, 34.0f }, "Внешний вид", &i_ap, false, false, [this] {
                set_settings_page(SettingsPage::Appearance);
            }, 9.0f, 12.0f);
            py += 44.0f;

            ui_draw::fill_rounded_rect(dc, { px, py, pw, 1.0f }, 0.5f, theme_.border_subtle.with_alpha(0.55f));
            py += 12.0f;

            // Global Hidden Opacity Slider
            ui_draw::draw_text(dc, gpu_, "Общая прозрачность в скрытом режиме:", { px, py, 270.0f, 24.0f }, 12.0f, theme_.text_secondary);
            RectF g_slider{ px + 275.0f, py, pw - 330.0f, 24.0f };
            ui_draw::draw_slider(dc, theme_, g_slider, cfg_.hidden_opacity / 100.0f, register_clicks && g_slider.contains(local_mouse.x, local_mouse.y));
            if (register_clicks) slider_regions_.push_back({ g_slider, "" });
            ui_draw::draw_text(dc, gpu_, std::to_string(cfg_.hidden_opacity) + "%", { g_slider.right() + 6.0f, py, 46.0f, 24.0f },
                               12.0f, theme_.text_primary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
            py += 34.0f;

            // Per-tile visibility & opacity list
            ui_draw::draw_text(dc, gpu_, "Видимость окон и виджетов в скрытом режиме:", { px, py, 360.0f, 20.0f }, 12.0f, theme_.text_primary, FontStyleKey::SemiBold);
            py += 24.0f;

            const auto& tiles = cfg_.active_board().tiles;
            if (tiles.empty()) {
                ui_draw::draw_text(dc, gpu_, "На текущей доске пока нет окон или виджетов.", { px, py + 12.0f, pw, 24.0f },
                                   12.0f, theme_.text_muted, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                int max_rows = std::max(1, static_cast<int>((drawer_r.bottom() - py - 14.0f) / 34.0f));
                per_tile_scroll_ = std::clamp(per_tile_scroll_, 0, std::max(0, static_cast<int>(tiles.size()) - max_rows));
                for (int i = per_tile_scroll_; i < static_cast<int>(tiles.size()) && (i - per_tile_scroll_) < max_rows; ++i) {
                    const auto& t = tiles[i];
                    RectF row_r{ px, py, pw, 30.0f };
                    ui_draw::fill_rounded_rect(dc, row_r, 8.0f, theme_.surface_card);

                    RectF ckr{ row_r.x + 8.0f, row_r.y + 2.0f, 230.0f, 26.0f };
                    std::string label = t.title.empty() ? grid_layout::tile_kind_to_string(t.kind) : t.title;
                    ui_draw::draw_checkbox(dc, gpu_, theme_, ckr, label, t.visible_when_hidden, register_clicks && ckr.contains(local_mouse.x, local_mouse.y));
                    std::string tid = t.id;
                    bool cur_vis = t.visible_when_hidden;
                    std::optional<int> cur_op = t.hidden_opacity_override;
                    if (register_clicks) {
                        click_regions_.push_back({ ckr, [this, tid, cur_vis, cur_op] {
                            if (cb_.on_tile_visibility_changed) cb_.on_tile_visibility_changed(tid, !cur_vis, cur_op);
                        }, "tvis_" + tid });
                    }

                    int eff_op = t.hidden_opacity_override.value_or(cfg_.hidden_opacity);
                    RectF tsl{ row_r.x + 248.0f, row_r.y + 3.0f, row_r.w - 314.0f, 24.0f };
                    ui_draw::draw_slider(dc, theme_, tsl, eff_op / 100.0f, register_clicks && tsl.contains(local_mouse.x, local_mouse.y), !t.visible_when_hidden);
                    if (register_clicks && t.visible_when_hidden) slider_regions_.push_back({ tsl, tid });

                    std::string val_s = !t.visible_when_hidden ? "Скрыто" : (std::to_string(eff_op) + "%");
                    ui_draw::draw_text(dc, gpu_, val_s, { tsl.right() + 6.0f, row_r.y, 54.0f, 30.0f },
                                       11.5f, theme_.text_secondary, FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
                    py += 34.0f;
                }
            }
        } else if (settings_page_ == SettingsPage::Hotkeys) {
            draw_subpage_header("Сочетания клавиш", "Сочетания клавиш для быстрой навигации и управления.");

            // Search bar (matches reference design)
            search_input_rect_ = { px, py, pw, 32.0f };
            bool s_hov = search_input_rect_.contains(mouse_dip_.x, mouse_dip_.y);
            ui_draw::fill_rounded_rect(dc, search_input_rect_, 8.0f, theme_.input_bg);
            ColorF s_border = search_focused_ ? theme_.border_accent : (s_hov ? theme_.border_accent.with_alpha(0.5f) : theme_.border_subtle);
            ui_draw::stroke_rounded_rect(dc, search_input_rect_, 8.0f, search_focused_ ? 1.4f : 1.0f, s_border);

            ui_draw::draw_icon(dc, ui_draw::IconId::Search, { px + 10.0f, py + 9.0f, 14.0f, 14.0f }, theme_.text_muted, 1.6f);
            RectF text_r{ px + 30.0f, py, pw - (hotkey_search_.empty() ? 40.0f : 64.0f), 32.0f };
            if (hotkey_search_.empty()) {
                std::string ph = search_focused_ ? "|" : "Поиск по сочетаниям клавиш...";
                ui_draw::draw_text(dc, gpu_, ph, text_r, 12.0f,
                                   search_focused_ ? theme_.text_primary : theme_.text_muted);
            } else {
                std::string q_utf8 = wide_to_utf8(hotkey_search_);
                if (search_focused_) q_utf8 += "|";
                ui_draw::draw_text(dc, gpu_, q_utf8, text_r, 12.0f, theme_.text_primary);

                RectF clr_r{ search_input_rect_.right() - 26.0f, py + 4.0f, 22.0f, 24.0f };
                bool clr_hov = register_clicks && clr_r.contains(local_mouse.x, local_mouse.y);
                ui_draw::draw_icon(dc, ui_draw::IconId::Close, clr_r.inset(5.0f, 6.0f),
                                   clr_hov ? theme_.text_primary : theme_.text_muted, 1.5f);
                if (register_clicks) {
                    click_regions_.push_back({ clr_r, [this] {
                        hotkey_search_.clear();
                        hotkey_scroll_ = 0;
                        invalidate();
                    }, "hk_search_clear" });
                }
            }
            py += 42.0f;

            struct HotkeyRowDef {
                const char* group;
                const char* title;
                HotkeyRecordTarget target;
                uint32_t vk;
                std::string display;
            };

            const std::vector<HotkeyRowDef> all_rows = {
                { "Оверлей", "Открыть / скрыть оверлей", HotkeyRecordTarget::ToggleOverlay, cfg_.hotkey_vk, cfg_.hotkey_display },
                { "Оверлей", "Захват активного окна", HotkeyRecordTarget::CaptureWindow, cfg_.capture_hotkey_vk, cfg_.capture_hotkey_display },
                { "Управление ячейками", "Перенос ячейки (удержание + ЛКМ)", HotkeyRecordTarget::DragModifier, cfg_.drag_hotkey_vk, cfg_.drag_hotkey_display },
                { "Управление ячейками", "Показ кнопок ячейки (удержание)", HotkeyRecordTarget::ControlsModifier, cfg_.controls_hotkey_vk, cfg_.controls_hotkey_display }
            };

            std::wstring needle = to_lower_wide(hotkey_search_);
            auto matches_search = [&](const HotkeyRowDef& row) {
                if (needle.empty()) return true;
                if (contains_ci_utf8(row.title, needle)) return true;
                if (contains_ci_utf8(row.group, needle)) return true;
                if (!row.display.empty() && contains_ci_utf8(row.display, needle)) return true;
                if (row.vk == 0 && contains_ci_utf8("отключено", needle)) return true;
                return false;
            };

            // Group matching rows while preserving order
            struct HotkeyGroup {
                std::string name;
                std::vector<HotkeyRowDef> items;
            };
            std::vector<HotkeyGroup> groups;
            for (const auto& r : all_rows) {
                if (!matches_search(r)) continue;
                if (groups.empty() || groups.back().name != r.group) {
                    groups.push_back({ r.group, { r } });
                } else {
                    groups.back().items.push_back(r);
                }
            }

            if (groups.empty()) {
                ui_draw::draw_text(dc, gpu_, "Ничего не найдено", { px, py + 28.0f, pw, 26.0f },
                                   12.5f, theme_.text_muted, FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                constexpr float kRowH = 40.0f;
                for (const auto& grp : groups) {
                    ui_draw::draw_text(dc, gpu_, grp.name, { px + 2.0f, py, pw, 20.0f },
                                       12.0f, theme_.text_secondary, FontStyleKey::SemiBold);
                    py += 24.0f;

                    float card_h = kRowH * static_cast<float>(grp.items.size());
                    RectF card_r{ px, py, pw, card_h };
                    ui_draw::fill_rounded_rect(dc, card_r, 10.0f, theme_.surface_card);
                    ui_draw::stroke_rounded_rect(dc, card_r, 10.0f, 1.0f, theme_.border_subtle);

                    for (size_t i = 0; i < grp.items.size(); ++i) {
                        const auto& item = grp.items[i];
                        float ry = py + static_cast<float>(i) * kRowH;
                        if (i > 0) {
                            ui_draw::fill_rounded_rect(dc, { px + 1.0f, ry, pw - 2.0f, 1.0f }, 0.0f,
                                                       theme_.border_subtle.with_alpha(0.55f));
                        }

                        bool is_rec = (record_target_ == item.target);
                        bool has_bind = (item.vk != 0 && !item.display.empty());

                        // Action title on the left
                        ui_draw::draw_text(dc, gpu_, item.title, { px + 14.0f, ry, pw - 230.0f, kRowH },
                                           12.5f, theme_.text_primary, FontStyleKey::SemiBold);

                        // Right side: Trash icon (when bound) + Keycap pill button
                        float right_x = px + pw - 12.0f;
                        if (has_bind && !is_rec) {
                            RectF trash_r{ right_x - 26.0f, ry + (kRowH - 26.0f) * 0.5f, 26.0f, 26.0f };
                            bool tr_hov = register_clicks && trash_r.contains(local_mouse.x, local_mouse.y);
                            if (tr_hov) {
                                ui_draw::fill_rounded_rect(dc, trash_r, 7.0f, theme_.danger_base.with_alpha(0.22f));
                            }
                            ui_draw::draw_icon(dc, ui_draw::IconId::Trash, trash_r.inset(5.0f, 5.0f),
                                               tr_hov ? theme_.danger_hover : theme_.text_muted, 1.55f);
                            HotkeyRecordTarget tgt = item.target;
                            if (register_clicks) {
                                click_regions_.push_back({ trash_r, [this, tgt] {
                                    cancel_hotkey_recording();
                                    if (cb_.on_hotkey_recorded) cb_.on_hotkey_recorded(tgt, 0, 0, "");
                                }, "hk_del_" + std::to_string(static_cast<int>(tgt)) });
                            }
                            right_x = trash_r.x - 8.0f;
                        }

                        std::string pill_text = is_rec
                            ? "Нажмите клавишу..."
                            : (has_bind ? item.display : "+ Назначить");
                        float pill_w = std::clamp<float>(static_cast<float>(pill_text.size()) * 7.2f + 26.0f, 76.0f, 196.0f);
                        RectF pill_r{ right_x - pill_w, ry + (kRowH - 26.0f) * 0.5f, pill_w, 26.0f };
                        bool p_hov = register_clicks && pill_r.contains(local_mouse.x, local_mouse.y);

                        ColorF p_bg = is_rec
                            ? theme_.accent_primary
                            : (has_bind ? (p_hov ? theme_.control_hover : theme_.surface_header)
                                        : (p_hov ? theme_.control_hover : theme_.control_idle.with_alpha(0.6f)));
                        ColorF p_brd = is_rec
                            ? theme_.border_accent
                            : (p_hov ? theme_.border_accent : theme_.border_subtle);
                        ColorF p_fg = is_rec
                            ? theme_.text_primary
                            : (has_bind ? theme_.text_primary : theme_.text_muted);

                        ui_draw::fill_rounded_rect(dc, pill_r, 12.0f, p_bg);
                        ui_draw::stroke_rounded_rect(dc, pill_r, 12.0f, 1.0f, p_brd);
                        ui_draw::draw_text(dc, gpu_, pill_text, pill_r.inset(8.0f, 0.0f), 11.5f, p_fg,
                                           FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);

                        HotkeyRecordTarget tgt = item.target;
                        if (register_clicks) {
                            click_regions_.push_back({ pill_r, [this, tgt] {
                                search_focused_ = false;
                                record_target_ = (record_target_ == tgt) ? HotkeyRecordTarget::None : tgt;
                                status_hint_.clear();
                                if (record_target_ != HotkeyRecordTarget::None) {
                                    SetForegroundWindow(hwnd_);
                                    SetFocus(hwnd_);
                                }
                                invalidate();
                            }, "hk_set_" + std::to_string(static_cast<int>(tgt)) });
                        }
                    }
                    py += card_h + 14.0f;
                }
            }

            if (!status_hint_.empty()) {
                ui_draw::draw_text(dc, gpu_, status_hint_, { px, drawer_r.bottom() - 22.0f, pw, 18.0f }, 11.0f, theme_.warning);
            }
        } else if (settings_page_ == SettingsPage::Toggles) {
            draw_subpage_header("Переключатели", "Кнопки ячейки, активный экран и автообновление с GitHub.");

            // Card container
            RectF card_r{ px, py, pw, 164.0f };
            ui_draw::fill_rounded_rect(dc, card_r, 10.0f, theme_.surface_card);
            ui_draw::stroke_rounded_rect(dc, card_r, 10.0f, 1.0f, theme_.border_subtle);

            float cy = py + 14.0f;
            float cx = px + 14.0f;

            // Row 1: Tile controls mode
            std::string key_lbl = cfg_.controls_hotkey_display.empty() ? "Клавиша" : cfg_.controls_hotkey_display;
            ui_draw::draw_text(dc, gpu_, "Кнопки ячейки:", { cx, cy, 136.0f, 30.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
            add_btn({ cx + 140.0f, cy, 164.0f, 30.0f }, key_lbl + " (под курсором)", nullptr,
                    cfg_.tile_controls_mode == TileControlsDisplayMode::AltHovered, false,
                    [this] { if (cfg_.tile_controls_mode != TileControlsDisplayMode::AltHovered && cb_.on_tile_controls_mode_changed) cb_.on_tile_controls_mode_changed(TileControlsDisplayMode::AltHovered); }, 8.0f, 11.5f);
            add_btn({ cx + 312.0f, cy, 112.0f, 30.0f }, key_lbl + " (все)", nullptr,
                    cfg_.tile_controls_mode == TileControlsDisplayMode::AltAll, false,
                    [this] { if (cfg_.tile_controls_mode != TileControlsDisplayMode::AltAll && cb_.on_tile_controls_mode_changed) cb_.on_tile_controls_mode_changed(TileControlsDisplayMode::AltAll); }, 8.0f, 11.5f);
            add_btn({ cx + 432.0f, cy, 104.0f, 30.0f }, "Всегда", nullptr,
                    cfg_.tile_controls_mode == TileControlsDisplayMode::Always, false,
                    [this] { if (cfg_.tile_controls_mode != TileControlsDisplayMode::Always && cb_.on_tile_controls_mode_changed) cb_.on_tile_controls_mode_changed(TileControlsDisplayMode::Always); }, 8.0f, 11.5f);

            cy += 44.0f;
            ui_draw::fill_rounded_rect(dc, { px + 1.0f, cy, pw - 2.0f, 1.0f }, 0.0f, theme_.border_subtle.with_alpha(0.55f));
            cy += 14.0f;

            // Row 2: Active monitor switcher
            auto mons = monitors_.monitors();
            ui_draw::draw_text(dc, gpu_, "Активный монитор:", { cx, cy, 136.0f, 30.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
            ui_draw::IconId i_mon = ui_draw::IconId::Monitor;
            add_btn({ cx + 140.0f, cy, 240.0f, 30.0f }, cur_mon_.label, &i_mon, false, false,
                    [this, count = static_cast<int>(mons.size())] {
                        if (count > 1 && cb_.on_monitor_changed) cb_.on_monitor_changed((cfg_.monitor_index + 1) % count);
                    }, 8.0f, 11.5f);

            cy += 44.0f;
            ui_draw::fill_rounded_rect(dc, { px + 1.0f, cy, pw - 2.0f, 1.0f }, 0.0f, theme_.border_subtle.with_alpha(0.55f));
            cy += 14.0f;

            // Row 3: GitHub Auto-Update
            ui_draw::draw_text(dc, gpu_, "Автообновление:", { cx, cy, 136.0f, 30.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
            add_btn({ cx + 140.0f, cy, 74.0f, 30.0f }, "Вкл", nullptr, cfg_.auto_update, false,
                    [this] { if (!cfg_.auto_update && cb_.on_toggle_auto_update) cb_.on_toggle_auto_update(true); }, 8.0f, 11.5f);
            add_btn({ cx + 222.0f, cy, 74.0f, 30.0f }, "Выкл", nullptr, !cfg_.auto_update, false,
                    [this] { if (cfg_.auto_update && cb_.on_toggle_auto_update) cb_.on_toggle_auto_update(false); }, 8.0f, 11.5f);
            add_btn({ cx + 304.0f, cy, 142.0f, 30.0f }, "Проверить сейчас", nullptr, false, false,
                    [this] { if (cb_.on_check_updates_now) cb_.on_check_updates_now(); }, 8.0f, 11.5f);
            ui_draw::draw_text(dc, gpu_, std::string("v") + kAppVersion,
                               { cx + 452.0f, cy, pw - 480.0f, 30.0f }, 11.5f, theme_.text_muted,
                               FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_TRAILING);
        } else if (settings_page_ == SettingsPage::Appearance) {
            draw_subpage_header("Внешний вид", "Перенос ячейки, уведомления, фон и расположение панели.");

            RectF card_r{ px, py, pw, 206.0f };
            ui_draw::fill_rounded_rect(dc, card_r, 10.0f, theme_.surface_card);
            ui_draw::stroke_rounded_rect(dc, card_r, 10.0f, 1.0f, theme_.border_subtle);

            float cy = py + 12.0f;
            float cx = px + 14.0f;

            // Row 1: Drag mode (Перенос ячейки)
            ui_draw::draw_text(dc, gpu_, "Перенос ячейки:", { cx, cy, 146.0f, 30.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
            add_btn({ cx + 150.0f, cy, 180.0f, 30.0f }, "Сразу за курсором", nullptr, cfg_.sync_window_during_drag, false,
                    [this] { if (!cfg_.sync_window_during_drag && cb_.on_toggle_sync_window_drag) cb_.on_toggle_sync_window_drag(true); }, 8.0f, 11.5f);
            add_btn({ cx + 338.0f, cy, 165.0f, 30.0f }, "Ghost (контур)", nullptr, !cfg_.sync_window_during_drag, false,
                    [this] { if (cfg_.sync_window_during_drag && cb_.on_toggle_sync_window_drag) cb_.on_toggle_sync_window_drag(false); }, 8.0f, 11.5f);
            cy += 42.0f;

            ui_draw::fill_rounded_rect(dc, { px + 1.0f, cy, pw - 2.0f, 1.0f }, 0.0f, theme_.border_subtle.with_alpha(0.55f));
            cy += 10.0f;

            // Row 2: Notifications (Уведомления)
            ui_draw::draw_text(dc, gpu_, "Уведомления:", { cx, cy, 146.0f, 30.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
            add_btn({ cx + 150.0f, cy, 100.0f, 30.0f }, "Всегда", nullptr, cfg_.notification_mode == NotificationDisplayMode::Always, false,
                    [this] { if (cb_.on_notification_mode_changed) cb_.on_notification_mode_changed(NotificationDisplayMode::Always); }, 8.0f, 11.5f);
            add_btn({ cx + 258.0f, cy, 116.0f, 30.0f }, "В оверлее", nullptr, cfg_.notification_mode == NotificationDisplayMode::OverlayOnly, false,
                    [this] { if (cb_.on_notification_mode_changed) cb_.on_notification_mode_changed(NotificationDisplayMode::OverlayOnly); }, 8.0f, 11.5f);
            cy += 42.0f;

            ui_draw::fill_rounded_rect(dc, { px + 1.0f, cy, pw - 2.0f, 1.0f }, 0.0f, theme_.border_subtle.with_alpha(0.55f));
            cy += 10.0f;

            // Row 3: Panel orientation (Ориентация панели)
            static constexpr const char* kEdges[] = { "Верх", "Низ", "Лево", "Право" };
            ui_draw::draw_text(dc, gpu_, "Ориентация панели:", { cx, cy, 146.0f, 30.0f }, 12.5f, theme_.text_primary, FontStyleKey::SemiBold);
            for (int i = 0; i < 4; ++i) {
                DockEdge e = static_cast<DockEdge>(i);
                add_btn({ cx + 150.0f + i * 80.0f, cy, 72.0f, 30.0f }, kEdges[i], nullptr, cfg_.dock_bar_edge == e, false,
                        [this, e] { if (cb_.on_dock_edge_changed) cb_.on_dock_edge_changed(e); }, 8.0f, 11.5f);
            }
            cy += 42.0f;

            ui_draw::fill_rounded_rect(dc, { px + 1.0f, cy, pw - 2.0f, 1.0f }, 0.0f, theme_.border_subtle.with_alpha(0.55f));
            cy += 10.0f;

            // Row 4: Checkboxes (Точки фона & Автоскрытие панели)
            RectF chk_dots{ cx, cy, 180.0f, 28.0f };
            ui_draw::draw_checkbox(dc, gpu_, theme_, chk_dots, "Точки фона", cfg_.show_backdrop_dots, register_clicks && chk_dots.contains(local_mouse.x, local_mouse.y));
            if (register_clicks) {
                click_regions_.push_back({ chk_dots, [this] { if (cb_.on_toggle_dots) cb_.on_toggle_dots(!cfg_.show_backdrop_dots); }, "chk_dots" });
            }

            RectF chk_auto{ cx + 200.0f, cy, 220.0f, 28.0f };
            ui_draw::draw_checkbox(dc, gpu_, theme_, chk_auto, "Автоскрытие панели", cfg_.dock_bar_auto_hide, register_clicks && chk_auto.contains(local_mouse.x, local_mouse.y));
            if (register_clicks) {
                click_regions_.push_back({ chk_auto, [this] { if (cb_.on_toggle_autohide) cb_.on_toggle_autohide(); }, "chk_autohide" });
            }
        }
    } else if (dt == DockTab::Plugins) {
        int active_n = plugins_.active_count();
        int total_n = static_cast<int>(plugins_.plugins().size());
        std::string title = "Плагины (активно " + std::to_string(active_n) + " из " + std::to_string(total_n) + ")";
        ui_draw::draw_text(dc, gpu_, title, { px, py, pw, 24.0f }, 14.0f, theme_.text_primary, FontStyleKey::SemiBold);
        py += 30.0f;

        ui_draw::draw_text(dc, gpu_,
            "Нативные плагины v4 (C ABI DLL + Zero-Code темы): открытый каталог сети, установка в 1 клик, автообновление с hot-swap и откатом.",
            { px, py, pw, 40.0f }, 12.0f, theme_.text_secondary, FontStyleKey::Regular,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        py += 52.0f;

        ui_draw::IconId i_pl = ui_draw::IconId::Plugins;
        add_btn({ px, py, 206.0f, 38.0f }, "Каталог плагинов (сеть)", &i_pl, true, false,
                [this] { if (cb_.on_open_plugin_catalog) cb_.on_open_plugin_catalog(); });
        add_btn({ px + 216.0f, py, 198.0f, 38.0f }, "Установленные плагины", nullptr, false, false,
                [this] { if (cb_.on_open_plugin_manager) cb_.on_open_plugin_manager(); });
        add_btn({ px + 424.0f, py, 152.0f, 38.0f }, "Сбросить все", nullptr, false, true,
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
            std::string fault_pid = pt->plugin_id;
            DWORD exc_code = 0;
            bool ok = true;
            {
                crash_guard::PluginCallScope scope(fault_pid.c_str());
                ok = call_dock_drawer_seh(pt->on_render_drawer, content_r.w, content_r.h, &dapi, pt->user_data, &exc_code);
            }
            dbridge.cleanup_clips();
            if (!ok) {
                close_drawer();
                plugins_.report_runtime_fault(fault_pid, format_dock_seh_reason("отрисовке вкладки панели", exc_code));
            } else {
                if (dbridge.requested_cursor.has_value()) {
                    plugin_drawer_cursor_ = *dbridge.requested_cursor;
                }
                if (dbridge.anim_requested) {
                    plugin_drawer_anim_requested_ = true;
                }
            }
        }
    }

    if (plugin_drawer_anim_requested_ && cb_.on_anim_needed) {
        cb_.on_anim_needed();
    }

    dc->PopAxisAlignedClip();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
}

int DockBarWindow::hit_test_hover_key(PointF pt) const {
    if (pt.x < -500.0f) return -1;
    PointF local{ pt.x - last_slide_dx_, pt.y - last_slide_dy_ };
    if (!search_input_rect_.empty() && search_input_rect_.contains(local.x, local.y)) return 20000;
    for (size_t i = 0; i < slider_regions_.size(); ++i) {
        if (slider_regions_[i].rect.contains(local.x, local.y)) return 10000 + static_cast<int>(i);
    }
    for (size_t i = 0; i < click_regions_.size(); ++i) {
        if (click_regions_[i].rect.contains(local.x, local.y)) return static_cast<int>(i);
    }
    return -1;
}

bool DockBarWindow::dispatch_plugin_tab_pointer(OvergridPointerEventKind kind, OvergridMouseButton btn,
                                                float lx, float ly, uint32_t buttons_down) {
    if (active_tab_ != DockTab::PluginTab || plugin_drawer_rect_.empty()) return false;
    const auto* pt = plugins_.find_dock_tab(active_plugin_tab_id_);
    if (!pt || !pt->on_pointer_event) return false;

    OvergridPointerEvent ev{};
    ev.kind = kind;
    ev.button = btn;
    ev.local_x = lx;
    ev.local_y = ly;
    ev.width = plugin_drawer_rect_.w;
    ev.height = plugin_drawer_rect_.h;
    ev.modifiers = dock_current_modifiers();
    ev.buttons_down = buttons_down;

    std::string fault_pid = pt->plugin_id;
    int handled_ret = 0;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(fault_pid.c_str());
        ok = call_dock_pointer_seh(pt->on_pointer_event, &ev, pt->user_data, &handled_ret, &exc_code);
    }
    if (!ok) {
        close_drawer();
        plugins_.report_runtime_fault(fault_pid, format_dock_seh_reason("обработке указателя вкладки панели", exc_code));
        return true;
    }
    if (handled_ret) invalidate();
    return true;
}

bool DockBarWindow::dispatch_plugin_tab_wheel(float lx, float ly, float dx, float dy) {
    if (active_tab_ != DockTab::PluginTab || plugin_drawer_rect_.empty()) return false;
    const auto* pt = plugins_.find_dock_tab(active_plugin_tab_id_);
    if (!pt || !pt->on_wheel) return false;

    std::string fault_pid = pt->plugin_id;
    int handled_ret = 0;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(fault_pid.c_str());
        ok = call_dock_wheel_seh(pt->on_wheel, lx, ly, dx, dy, dock_current_modifiers(), pt->user_data, &handled_ret, &exc_code);
    }
    if (!ok) {
        close_drawer();
        plugins_.report_runtime_fault(fault_pid, format_dock_seh_reason("прокрутке вкладки панели", exc_code));
        return true;
    }
    if (handled_ret) invalidate();
    return handled_ret != 0;
}

bool DockBarWindow::dispatch_plugin_tab_key(OvergridKeyEventKind kind, uint32_t vk, uint32_t codepoint, bool is_repeat) {
    if (active_tab_ != DockTab::PluginTab) return false;
    const auto* pt = plugins_.find_dock_tab(active_plugin_tab_id_);
    if (!pt || !pt->on_key_event) return false;

    OvergridKeyEvent ev{};
    ev.kind = kind;
    ev.vk_code = vk;
    ev.codepoint = codepoint;
    ev.modifiers = dock_current_modifiers();
    ev.is_repeat = is_repeat ? 1 : 0;

    std::string fault_pid = pt->plugin_id;
    int handled_ret = 0;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(fault_pid.c_str());
        ok = call_dock_key_seh(pt->on_key_event, &ev, pt->user_data, &handled_ret, &exc_code);
    }
    if (!ok) {
        close_drawer();
        plugins_.report_runtime_fault(fault_pid, format_dock_seh_reason("обработке клавиши вкладки панели", exc_code));
        return true;
    }
    if (handled_ret) invalidate();
    return handled_ret != 0;
}

void DockBarWindow::handle_hotkey_keydown(WPARAM vk) {
    if (record_target_ == HotkeyRecordTarget::None) return;
    if (vk == VK_ESCAPE) {
        cancel_hotkey_recording();
        return;
    }

    // Hold-key hotkeys (DragModifier, ControlsModifier) accept any single key including Alt/Ctrl/Shift/Space
    if (record_target_ == HotkeyRecordTarget::DragModifier ||
        record_target_ == HotkeyRecordTarget::ControlsModifier) {
        uint32_t norm_vk = static_cast<uint32_t>(vk);
        if (norm_vk == VK_LMENU || norm_vk == VK_RMENU) norm_vk = VK_MENU;
        else if (norm_vk == VK_LCONTROL || norm_vk == VK_RCONTROL) norm_vk = VK_CONTROL;
        else if (norm_vk == VK_LSHIFT || norm_vk == VK_RSHIFT) norm_vk = VK_SHIFT;
        else if (norm_vk == VK_RWIN) norm_vk = VK_LWIN;

        std::string disp = vk_to_key_name(norm_vk);
        auto target = record_target_;
        record_target_ = HotkeyRecordTarget::None;
        status_hint_.clear();
        if (cb_.on_hotkey_recorded) cb_.on_hotkey_recorded(target, 0, norm_vk, disp);
        invalidate();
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

void DockBarWindow::handle_left_button_down(WPARAM wparam, LPARAM lparam) {
    mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                   static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
    PointF local{ mouse_dip_.x - last_slide_dx_, mouse_dip_.y - last_slide_dy_ };

    for (const auto& sl : slider_regions_) {
        if (sl.rect.contains(local.x, local.y)) {
            dragging_slider_ = true;
            dragging_slider_tile_ = sl.tile_id;
            SetCapture(hwnd_);
            float t = std::clamp((local.x - (sl.rect.x + 8.0f)) / std::max(4.0f, sl.rect.w - 16.0f), 0.0f, 1.0f);
            int val = static_cast<int>(std::lround(t * 100.0f));
            if (sl.tile_id.empty()) {
                if (cb_.on_global_opacity_changed) cb_.on_global_opacity_changed(val);
            } else if (cb_.on_tile_visibility_changed) {
                cb_.on_tile_visibility_changed(sl.tile_id, true, val);
            }
            invalidate();
            return;
        }
    }
    // Forward clicks inside an open plugin drawer tab
    if (active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(local.x, local.y)) {
        if (const auto* pt = plugins_.find_dock_tab(active_plugin_tab_id_)) {
            if (pt->on_key_event) {
                plugin_drawer_focused_ = true;
                SetForegroundWindow(hwnd_);
                SetFocus(hwnd_);
            }
            if (pt->on_pointer_event) {
                dispatch_plugin_tab_pointer(
                    OVERGRID_POINTER_DOWN, OVERGRID_BTN_LEFT,
                    local.x - plugin_drawer_rect_.x, local.y - plugin_drawer_rect_.y,
                    dock_buttons_mask(wparam) | (1u << OVERGRID_BTN_LEFT));
                return;
            }
            if (pt->on_click_drawer) {
                std::string fault_pid = pt->plugin_id;
                int clicked = 0;
                DWORD exc_code = 0;
                bool ok = true;
                {
                    crash_guard::PluginCallScope scope(fault_pid.c_str());
                    ok = call_dock_click_seh(pt->on_click_drawer,
                                             local.x - plugin_drawer_rect_.x,
                                             local.y - plugin_drawer_rect_.y,
                                             plugin_drawer_rect_.w, plugin_drawer_rect_.h,
                                             pt->user_data, &clicked, &exc_code);
                }
                if (!ok) {
                    close_drawer();
                    plugins_.report_runtime_fault(fault_pid, format_dock_seh_reason("клике во вкладке панели", exc_code));
                    return;
                }
                if (clicked) {
                    invalidate();
                    return;
                }
            }
        }
    } else {
        plugin_drawer_focused_ = false;
    }
    // Copy regions before invoking since click can trigger re-render
    auto regions = click_regions_;
    for (const auto& r : regions) {
        if (r.rect.contains(local.x, local.y)) {
            if (r.on_click) r.on_click();
            invalidate();
            return;
        }
    }
    // Focus / unfocus hotkey search box
    if (active_tab_ == DockTab::Settings && settings_page_ == SettingsPage::Hotkeys &&
        !search_input_rect_.empty() && search_input_rect_.contains(local.x, local.y)) {
        cancel_hotkey_recording();
        search_focused_ = true;
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        invalidate();
        return;
    }
    if (search_focused_) {
        search_focused_ = false;
        invalidate();
    }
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
            if (active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                bool dispatched_v4 = dispatch_plugin_tab_pointer(
                    OVERGRID_POINTER_MOVE, OVERGRID_BTN_NONE,
                    mouse_dip_.x - plugin_drawer_rect_.x, mouse_dip_.y - plugin_drawer_rect_.y,
                    dock_buttons_mask(wparam));
                if (!dispatched_v4) invalidate();
                return 0;
            }
            int hk = hit_test_hover_key(mouse_dip_);
            if (hk != last_hover_key_) {
                last_hover_key_ = hk;
                invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            handled = true;
            tracking_mouse_ = false;
            mouse_dip_ = { -10000, -10000 };
            plugin_drawer_cursor_ = OVERGRID_CURSOR_ARROW;
            if (active_tab_ == DockTab::PluginTab) {
                dispatch_plugin_tab_pointer(OVERGRID_POINTER_LEAVE, OVERGRID_BTN_NONE, -10000.0f, -10000.0f, 0);
            }
            if (last_hover_key_ != -1 || active_tab_ == DockTab::PluginTab) {
                last_hover_key_ = -1;
                invalidate();
            }
            schedule_auto_hide_check();
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lparam) == HTCLIENT && active_tab_ == DockTab::PluginTab &&
                plugin_drawer_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                HCURSOR cur = LoadCursorW(nullptr, IDC_ARROW);
                switch (plugin_drawer_cursor_) {
                    case OVERGRID_CURSOR_HAND:    cur = LoadCursorW(nullptr, IDC_HAND); break;
                    case OVERGRID_CURSOR_IBEAM:   cur = LoadCursorW(nullptr, IDC_IBEAM); break;
                    case OVERGRID_CURSOR_SIZE_WE: cur = LoadCursorW(nullptr, IDC_SIZEWE); break;
                    case OVERGRID_CURSOR_SIZE_NS: cur = LoadCursorW(nullptr, IDC_SIZENS); break;
                    case OVERGRID_CURSOR_HIDDEN:  cur = nullptr; break;
                    default: break;
                }
                SetCursor(cur);
                handled = true;
                return TRUE;
            }
            break;
        }
        case WM_TIMER: {
            if (wparam == kAutoHideTimerId) {
                handled = true;
                cancel_auto_hide_check();
                if (cfg_.dock_bar_auto_hide && auto_revealed_ &&
                    record_target_ == HotkeyRecordTarget::None && !search_focused_ && !dragging_slider_ &&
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
            handle_left_button_down(wparam, lparam);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            PointF local{ mouse_dip_.x - last_slide_dx_, mouse_dip_.y - last_slide_dy_ };
            if (active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(local.x, local.y)) {
                if (dispatch_plugin_tab_pointer(OVERGRID_POINTER_DOUBLE_CLICK, OVERGRID_BTN_LEFT,
                                                local.x - plugin_drawer_rect_.x, local.y - plugin_drawer_rect_.y,
                                                dock_buttons_mask(wparam) | (1u << OVERGRID_BTN_LEFT))) {
                    return 0;
                }
            }
            // Treat double-clicks on DockBar buttons as normal rapid clicks so every press registers
            // even during opening/closing animations!
            handle_left_button_down(wparam, lparam);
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
            if (msg == WM_LBUTTONUP && active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                               static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
                if (dispatch_plugin_tab_pointer(OVERGRID_POINTER_UP, OVERGRID_BTN_LEFT,
                                                mouse_dip_.x - plugin_drawer_rect_.x, mouse_dip_.y - plugin_drawer_rect_.y,
                                                dock_buttons_mask(wparam))) {
                    handled = true;
                    return 0;
                }
            }
            break;
        }
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP: {
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (active_tab_ == DockTab::PluginTab && plugin_drawer_rect_.contains(mouse_dip_.x, mouse_dip_.y)) {
                OvergridPointerEventKind kind = (msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) ? OVERGRID_POINTER_DOWN : OVERGRID_POINTER_UP;
                OvergridMouseButton btn = (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? OVERGRID_BTN_RIGHT : OVERGRID_BTN_MIDDLE;
                if (dispatch_plugin_tab_pointer(kind, btn,
                                                mouse_dip_.x - plugin_drawer_rect_.x, mouse_dip_.y - plugin_drawer_rect_.y,
                                                dock_buttons_mask(wparam))) {
                    handled = true;
                    return 0;
                }
            }
            break;
        }
        case WM_KILLFOCUS: {
            plugin_drawer_focused_ = false;
            if (search_focused_) {
                search_focused_ = false;
                invalidate();
            }
            break;
        }
        case WM_CHAR: {
            if (search_focused_ && active_tab_ == DockTab::Settings && settings_page_ == SettingsPage::Hotkeys) {
                handled = true;
                wchar_t ch = static_cast<wchar_t>(wparam);
                if (ch >= 32 && ch != 0x7F && hotkey_search_.size() < 48) {
                    hotkey_search_.push_back(ch);
                    hotkey_scroll_ = 0;
                    invalidate();
                }
                return 0;
            }
            if (plugin_drawer_focused_ && active_tab_ == DockTab::PluginTab) {
                if (dispatch_plugin_tab_key(OVERGRID_KEY_CHAR, 0, static_cast<uint32_t>(wparam), ((lparam & (1 << 30)) != 0))) {
                    handled = true;
                    return 0;
                }
            }
            break;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            if (active_tab_ == DockTab::PluginTab && !plugin_drawer_rect_.empty()) {
                POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
                ScreenToClient(hwnd_, &pt);
                float dx_dip = static_cast<float>(pt.x) / dpi_scale_;
                float dy_dip = static_cast<float>(pt.y) / dpi_scale_;
                if (plugin_drawer_rect_.contains(dx_dip, dy_dip)) {
                    float steps = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / static_cast<float>(WHEEL_DELTA);
                    if (dispatch_plugin_tab_wheel(dx_dip - plugin_drawer_rect_.x, dy_dip - plugin_drawer_rect_.y,
                                                  msg == WM_MOUSEHWHEEL ? steps : 0.0f,
                                                  msg == WM_MOUSEWHEEL ? steps : 0.0f)) {
                        handled = true;
                        return 0;
                    }
                }
            }
            if (msg == WM_MOUSEWHEEL && active_tab_ == DockTab::Settings && settings_page_ == SettingsPage::Main) {
                handled = true;
                int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                per_tile_scroll_ = std::max(0, per_tile_scroll_ + (delta > 0 ? -1 : 1));
                invalidate();
                return 0;
            }
            break;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (plugin_drawer_focused_ && active_tab_ == DockTab::PluginTab) {
                if (dispatch_plugin_tab_key(OVERGRID_KEY_UP, static_cast<uint32_t>(wparam), 0, false)) {
                    handled = true;
                    return 0;
                }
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
            if (plugin_drawer_focused_ && active_tab_ == DockTab::PluginTab) {
                if (dispatch_plugin_tab_key(OVERGRID_KEY_DOWN, static_cast<uint32_t>(wparam), 0, ((lparam & (1 << 30)) != 0))) {
                    handled = true;
                    return 0;
                }
            }
            if (search_focused_ && active_tab_ == DockTab::Settings && settings_page_ == SettingsPage::Hotkeys) {
                handled = true;
                if (wparam == VK_ESCAPE) {
                    if (!hotkey_search_.empty()) {
                        hotkey_search_.clear();
                    } else {
                        search_focused_ = false;
                    }
                    invalidate();
                    return 0;
                }
                if (wparam == VK_BACK && !hotkey_search_.empty()) {
                    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) hotkey_search_.clear();
                    else hotkey_search_.pop_back();
                    invalidate();
                    return 0;
                }
                return 0;
            }
            if (wparam == VK_ESCAPE && active_tab_ != DockTab::None) {
                handled = true;
                if (active_tab_ == DockTab::Settings && settings_page_ != SettingsPage::Main) {
                    set_settings_page(SettingsPage::Main);
                } else {
                    close_drawer();
                }
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
