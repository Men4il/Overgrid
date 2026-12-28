#include "ui/widget_tile_window.hpp"
#include "core/crash_guard.hpp"
#include "render/ui_draw.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace overgrid {

namespace {

bool call_widget_render_seh(OvergridWidgetRenderFn fn, const char* id, float w, float h,
                            const OvergridDrawApi* api, void* ud, DWORD* exc_code_out) {
    __try {
        fn(id, w, h, api, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_widget_click_seh(OvergridWidgetClickFn fn, const char* id, float lx, float ly,
                           float w, float h, void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(id, lx, ly, w, h, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_widget_pointer_seh(OvergridWidgetPointerFn fn, const char* id, const OvergridPointerEvent* ev,
                             void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(id, ev, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_widget_wheel_seh(OvergridWidgetWheelFn fn, const char* id, float lx, float ly,
                           float dx, float dy, uint32_t mods, void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(id, lx, ly, dx, dy, mods, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_widget_key_seh(OvergridWidgetKeyFn fn, const char* id, const OvergridKeyEvent* ev,
                         void* ud, int* ret_out, DWORD* exc_code_out) {
    __try {
        int r = fn(id, ev, ud);
        if (ret_out) *ret_out = r;
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_widget_focus_seh(OvergridWidgetFocusFn fn, const char* id, int has_focus,
                           void* ud, DWORD* exc_code_out) {
    __try {
        fn(id, has_focus, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

std::string format_cb_seh_reason(const char* what, DWORD code) {
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "Сбой в %s (0x%08lX)", what, static_cast<unsigned long>(code));
    return buf;
}

uint32_t current_overgrid_modifiers() {
    uint32_t m = OVERGRID_MOD_NONE;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) m |= OVERGRID_MOD_SHIFT;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) m |= OVERGRID_MOD_CTRL;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0) m |= OVERGRID_MOD_ALT;
    if ((GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0) m |= OVERGRID_MOD_WIN;
    return m;
}

uint32_t buttons_mask_from_wparam(WPARAM wparam) {
    uint32_t mask = 0;
    if (wparam & MK_LBUTTON)  mask |= (1u << OVERGRID_BTN_LEFT);
    if (wparam & MK_RBUTTON)  mask |= (1u << OVERGRID_BTN_RIGHT);
    if (wparam & MK_MBUTTON)  mask |= (1u << OVERGRID_BTN_MIDDLE);
    if (wparam & MK_XBUTTON1) mask |= (1u << OVERGRID_BTN_X1);
    if (wparam & MK_XBUTTON2) mask |= (1u << OVERGRID_BTN_X2);
    return mask;
}

} // namespace

WidgetTileWindow::WidgetTileWindow(GpuContext& gpu, OverlayConfig& cfg, ThemePalette& theme,
                                   PluginManager& plugins, BuiltinWidgets& widgets,
                                   std::string tile_id, Callbacks cb)
    : DCompWindow(gpu), cfg_(cfg), theme_(theme), plugins_(plugins), widgets_(widgets),
      tile_id_(std::move(tile_id)), cb_(std::move(cb)) {}

WidgetTileWindow::~WidgetTileWindow() {
    detach_all_surfaces();
    destroy_notes_editor();
    if (notes_font_) DeleteObject(notes_font_);
    if (notes_bg_brush_) DeleteObject(notes_bg_brush_);
}

bool WidgetTileWindow::create(HINSTANCE hinst) {
    hinst_ = hinst;
    notes_font_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    notes_bg_brush_ = CreateSolidBrush(RGB(35, 35, 35));
    bool ok = create_window(
        hinst,
        L"OvergridNativeWidgetTile",
        L"Overgrid Widget",
        WS_POPUP | WS_CLIPCHILDREN,
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        -32000, -32000, 120, 90);
    if (ok) {
        // Keep widget tiles strictly inside Layer 3 even when activated for keyboard focus.
        set_lock_external_zorder(true);
    }
    return ok;
}

void WidgetTileWindow::destroy_notes_editor() {
    if (notes_edit_) {
        DestroyWindow(notes_edit_);
        notes_edit_ = nullptr;
    }
}

void WidgetTileWindow::ensure_notes_editor(const TileItem& tile) {
    if (tile.kind != TileKind::NotesWidget) {
        destroy_notes_editor();
        return;
    }
    if (!notes_edit_ && hwnd_) {
        notes_edit_ = CreateWindowExW(
            0, L"EDIT", utf8_to_wide(tile.notes_text).c_str(),
            WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            0, 0, 100, 100, hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kNotesCtrlId)), hinst_, nullptr);
        if (notes_edit_ && notes_font_) {
            SendMessageW(notes_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(notes_font_), TRUE);
        }
    }
}

void WidgetTileWindow::sync_notes_editor_layout(const TileItem& tile) {
    ensure_notes_editor(tile);
    if (!notes_edit_) return;
    if (!is_open_ || alpha_ <= 0.01f) {
        ShowWindow(notes_edit_, SW_HIDE);
        return;
    }
    int x = static_cast<int>(std::lround(12.0f * dpi_scale_));
    int y = static_cast<int>(std::lround(34.0f * dpi_scale_));
    int w = std::max<int>(40, static_cast<int>(std::lround((dip_width() - 24.0f) * dpi_scale_)));
    int h = std::max<int>(30, static_cast<int>(std::lround((dip_height() - 46.0f) * dpi_scale_)));
    MoveWindow(notes_edit_, x, y, w, h, TRUE);
    ShowWindow(notes_edit_, SW_SHOW);
}

// ============================================================================
// SDK v4 Embedded Surface Slot (DComp Visual / DXGI SwapChain / Child HWND)
// ============================================================================

void WidgetTileWindow::on_dcomp_tree_recreated() {
    // Release stale DComp/SwapChain surface bindings from the lost GPU device;
    // plugins receive OVERGRID_HOOK_GPU_DEVICE_LOST / RESTORED and will re-attach cleanly.
    for (auto& s : surfaces_) {
        if (s.kind != OVERGRID_SURFACE_CHILD_HWND) {
            s.attached_to_tree = false;
            s.clip.Reset();
            if (s.wrapper_visual) {
                s.wrapper_visual->RemoveAllVisuals();
                s.wrapper_visual->SetContent(nullptr);
            }
            s.wrapper_visual.Reset();
            s.child_visual.Reset();
            s.swapchain.Reset();
        }
    }
    std::erase_if(surfaces_, [](const EmbeddedSurface& s) {
        return s.kind != OVERGRID_SURFACE_CHILD_HWND;
    });
}

void WidgetTileWindow::release_surface_entry(EmbeddedSurface& s) {
    if (s.kind == OVERGRID_SURFACE_CHILD_HWND) {
        if (s.child_hwnd && IsWindow(s.child_hwnd)) {
            ShowWindow(s.child_hwnd, SW_HIDE);
            SetWindowRgn(s.child_hwnd, nullptr, FALSE);
            EnableWindow(s.child_hwnd, TRUE);
            if (GetParent(s.child_hwnd) == hwnd_) {
                SetParent(s.child_hwnd, s.prev_parent);
            }
        }
        s.child_hwnd = nullptr;
        return;
    }

    IDCompositionVisual* layer = s.z_below_widget_ui ? surface_under_layer() : surface_over_layer();
    if (s.attached_to_tree && layer && s.wrapper_visual) {
        layer->RemoveVisual(s.wrapper_visual.Get());
    }
    s.attached_to_tree = false;
    if (s.wrapper_visual) {
        s.wrapper_visual->SetClip(static_cast<IDCompositionClip*>(nullptr));
        s.wrapper_visual->RemoveAllVisuals();
        s.wrapper_visual->SetContent(nullptr);
    }
    s.clip.Reset();
    s.wrapper_visual.Reset();
    s.child_visual.Reset();
    s.swapchain.Reset();
}

void WidgetTileWindow::apply_surface_layout(EmbeddedSurface& s) {
    const float inset = 0.5f; // Matches card RectF{ 0.5f, 0.5f, W - 1.0f, H - 1.0f }
    float ox = (inset + s.local_x) * dpi_scale_;
    float oy = (inset + s.local_y) * dpi_scale_;
    float sw = std::max(0.0f, s.local_w * dpi_scale_);
    float sh = std::max(0.0f, s.local_h * dpi_scale_);
    float sr = std::max(0.0f, s.corner_radius * dpi_scale_);

    if (s.kind == OVERGRID_SURFACE_CHILD_HWND) {
        if (!s.child_hwnd || !IsWindow(s.child_hwnd)) return;
        bool should_show = s.visible && is_visible() && alpha_ > 0.01f && sw >= 1.0f && sh >= 1.0f;
        if (!should_show) {
            ShowWindow(s.child_hwnd, SW_HIDE);
            return;
        }
        int px = static_cast<int>(std::lround(ox));
        int py = static_cast<int>(std::lround(oy));
        int pw = std::max(1, static_cast<int>(std::lround(sw)));
        int ph = std::max(1, static_cast<int>(std::lround(sh)));
        EnableWindow(s.child_hwnd, (is_open_ && s.pass_input) ? TRUE : FALSE);
        SetWindowPos(s.child_hwnd, s.z_below_widget_ui ? HWND_BOTTOM : HWND_TOP,
                     px, py, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (sr > 0.5f) {
            int dia = static_cast<int>(std::lround(sr * 2.0f));
            HRGN rgn = CreateRoundRectRgn(0, 0, pw + 1, ph + 1, dia, dia);
            if (rgn) SetWindowRgn(s.child_hwnd, rgn, TRUE);
        } else {
            SetWindowRgn(s.child_hwnd, nullptr, TRUE);
        }
        return;
    }

    if (!s.wrapper_visual || !gpu_.dcomp_device()) return;
    IDCompositionVisual* layer = s.z_below_widget_ui ? surface_under_layer() : surface_over_layer();
    if (!layer) return;

    bool should_attach = s.visible && sw >= 1.0f && sh >= 1.0f;
    if (should_attach && !s.attached_to_tree) {
        layer->AddVisual(s.wrapper_visual.Get(), TRUE, nullptr);
        s.attached_to_tree = true;
    } else if (!should_attach && s.attached_to_tree) {
        layer->RemoveVisual(s.wrapper_visual.Get());
        s.attached_to_tree = false;
    }

    if (should_attach) {
        s.wrapper_visual->SetOffsetX(ox);
        s.wrapper_visual->SetOffsetY(oy);
        if (!s.clip) {
            gpu_.dcomp_device()->CreateRectangleClip(&s.clip);
        }
        if (s.clip) {
            s.clip->SetLeft(0.0f);
            s.clip->SetTop(0.0f);
            s.clip->SetRight(sw);
            s.clip->SetBottom(sh);
            s.clip->SetTopLeftRadiusX(sr);
            s.clip->SetTopLeftRadiusY(sr);
            s.clip->SetTopRightRadiusX(sr);
            s.clip->SetTopRightRadiusY(sr);
            s.clip->SetBottomLeftRadiusX(sr);
            s.clip->SetBottomLeftRadiusY(sr);
            s.clip->SetBottomRightRadiusX(sr);
            s.clip->SetBottomRightRadiusY(sr);
            s.wrapper_visual->SetClip(s.clip.Get());
        }
    }
    gpu_.commit_dcomp();
}

void WidgetTileWindow::sync_embedded_surfaces() {
    for (auto& s : surfaces_) {
        apply_surface_layout(s);
    }
}

bool WidgetTileWindow::attach_surface(uint64_t surface_id, const std::string& plugin_id, const OvergridSurfaceDesc& desc) {
    if (surface_id == 0 || !desc.native_handle || !hwnd_) return false;

    EmbeddedSurface entry;
    entry.id = surface_id;
    entry.plugin_id = plugin_id;
    entry.kind = desc.kind;
    entry.z_below_widget_ui = (desc.z_below_widget_ui != 0);
    entry.pass_input = (desc.pass_input_to_surface != 0);
    entry.visible = true;
    entry.local_x = desc.local_x;
    entry.local_y = desc.local_y;
    entry.local_w = std::max(0.0f, desc.local_w);
    entry.local_h = std::max(0.0f, desc.local_h);
    entry.corner_radius = std::max(0.0f, desc.corner_radius);

    if (desc.kind == OVERGRID_SURFACE_CHILD_HWND) {
        HWND ch = reinterpret_cast<HWND>(desc.native_handle);
        if (!IsWindow(ch)) return false;
        entry.child_hwnd = ch;
        entry.prev_parent = GetParent(ch);
        entry.prev_style = GetWindowLongPtrW(ch, GWL_STYLE);
        LONG_PTR style = (entry.prev_style & ~static_cast<LONG_PTR>(WS_POPUP)) | WS_CHILD;
        SetWindowLongPtrW(ch, GWL_STYLE, style);
        SetParent(ch, hwnd_);
        apply_surface_layout(entry);
        surfaces_.push_back(std::move(entry));
        invalidate();
        return true;
    }

    if (!ensure_gpu_resources() || !gpu_.dcomp_device()) return false;
    if (FAILED(gpu_.dcomp_device()->CreateVisual(&entry.wrapper_visual)) || !entry.wrapper_visual) {
        return false;
    }

    if (desc.kind == OVERGRID_SURFACE_DCOMP_VISUAL) {
        auto* pv = static_cast<IDCompositionVisual*>(desc.native_handle);
        entry.child_visual = pv;
        if (FAILED(entry.wrapper_visual->AddVisual(pv, FALSE, nullptr))) {
            return false;
        }
    } else if (desc.kind == OVERGRID_SURFACE_DXGI_SWAPCHAIN) {
        auto* sc = static_cast<IDXGISwapChain1*>(desc.native_handle);
        entry.swapchain = sc;
        if (FAILED(entry.wrapper_visual->SetContent(sc))) {
            return false;
        }
    } else {
        return false;
    }

    apply_surface_layout(entry);
    surfaces_.push_back(std::move(entry));
    invalidate();
    return true;
}

bool WidgetTileWindow::update_surface_rect(uint64_t surface_id, float lx, float ly, float lw, float lh,
                                           float corner_radius, bool visible) {
    for (auto& s : surfaces_) {
        if (s.id != surface_id) continue;
        bool hole_changed = s.z_below_widget_ui && (
            s.visible != visible ||
            std::fabs(s.local_x - lx) > 0.2f ||
            std::fabs(s.local_y - ly) > 0.2f ||
            std::fabs(s.local_w - lw) > 0.2f ||
            std::fabs(s.local_h - lh) > 0.2f ||
            std::fabs(s.corner_radius - corner_radius) > 0.2f);
        s.local_x = lx;
        s.local_y = ly;
        s.local_w = std::max(0.0f, lw);
        s.local_h = std::max(0.0f, lh);
        s.corner_radius = std::max(0.0f, corner_radius);
        s.visible = visible;
        apply_surface_layout(s);
        if (hole_changed) invalidate();
        return true;
    }
    return false;
}

bool WidgetTileWindow::detach_surface(uint64_t surface_id) {
    for (auto it = surfaces_.begin(); it != surfaces_.end(); ++it) {
        if (it->id == surface_id) {
            bool was_under = it->z_below_widget_ui;
            release_surface_entry(*it);
            surfaces_.erase(it);
            gpu_.commit_dcomp();
            if (was_under) invalidate();
            return true;
        }
    }
    return false;
}

void WidgetTileWindow::detach_surfaces_for_plugin(const std::string& plugin_id) {
    bool any = false;
    for (auto it = surfaces_.begin(); it != surfaces_.end(); ) {
        if (it->plugin_id == plugin_id) {
            release_surface_entry(*it);
            it = surfaces_.erase(it);
            any = true;
        } else {
            ++it;
        }
    }
    if (any) {
        gpu_.commit_dcomp();
        invalidate();
    }
}

void WidgetTileWindow::detach_all_surfaces() {
    if (surfaces_.empty()) return;
    for (auto& s : surfaces_) {
        release_surface_entry(s);
    }
    surfaces_.clear();
    gpu_.commit_dcomp();
}

bool WidgetTileWindow::has_surface(uint64_t surface_id) const {
    for (const auto& s : surfaces_) {
        if (s.id == surface_id) return true;
    }
    return false;
}

// ============================================================================
// SDK v4 Input Capture, Focus & Cursor
// ============================================================================

void WidgetTileWindow::set_plugin_pointer_capture(bool capture) {
    if (!hwnd_) return;
    if (capture) {
        pointer_captured_ = true;
        SetCapture(hwnd_);
    } else {
        pointer_captured_ = false;
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
    }
}

void WidgetTileWindow::cancel_pointer_capture() {
    if (!pointer_captured_ && GetCapture() != hwnd_) return;
    bool was_captured = pointer_captured_;
    pointer_captured_ = false;
    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    if (was_captured) {
        dispatch_plugin_pointer(OVERGRID_POINTER_CANCEL, OVERGRID_BTN_NONE,
                                mouse_dip_.x - 0.5f, mouse_dip_.y - 0.5f, 0);
    }
}

void WidgetTileWindow::set_plugin_focus(bool focus) {
    if (!hwnd_) return;
    if (focus) {
        if (is_open_ && is_visible()) {
            SetForegroundWindow(hwnd_);
            SetFocus(hwnd_);
            notify_plugin_focus(true);
        }
    } else {
        if (GetFocus() == hwnd_) {
            SetFocus(nullptr);
        }
        notify_plugin_focus(false);
    }
}

void WidgetTileWindow::notify_plugin_focus(bool focused) {
    if (has_widget_focus_ == focused) return;
    has_widget_focus_ = focused;

    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind != TileKind::PluginWidget) return;
    const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id);
    if (!pw || !pw->on_focus_changed) return;

    std::string pid = pw->plugin_id;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_widget_focus_seh(pw->on_focus_changed, tile->id.c_str(), focused ? 1 : 0, pw->user_data, &exc_code);
    }
    if (!ok) {
        plugins_.report_runtime_fault(pid, format_cb_seh_reason("смене фокуса виджета", exc_code));
    }
}

HCURSOR WidgetTileWindow::resolve_plugin_cursor() const {
    switch (plugin_cursor_) {
        case OVERGRID_CURSOR_HAND:    return LoadCursorW(nullptr, IDC_HAND);
        case OVERGRID_CURSOR_IBEAM:   return LoadCursorW(nullptr, IDC_IBEAM);
        case OVERGRID_CURSOR_SIZE_WE: return LoadCursorW(nullptr, IDC_SIZEWE);
        case OVERGRID_CURSOR_SIZE_NS: return LoadCursorW(nullptr, IDC_SIZENS);
        case OVERGRID_CURSOR_HIDDEN:  return nullptr;
        case OVERGRID_CURSOR_ARROW:
        default:                      return LoadCursorW(nullptr, IDC_ARROW);
    }
}

bool WidgetTileWindow::dispatch_plugin_pointer(OvergridPointerEventKind kind, OvergridMouseButton btn,
                                               float lx, float ly, uint32_t buttons_down) {
    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind != TileKind::PluginWidget) return false;
    const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id);
    if (!pw || !pw->on_pointer_event) return false;

    RectF r{ 0.5f, 0.5f, std::max(1.0f, dip_width() - 1.0f), std::max(1.0f, dip_height() - 1.0f) };
    OvergridPointerEvent ev{};
    ev.kind = kind;
    ev.button = btn;
    ev.local_x = lx;
    ev.local_y = ly;
    ev.width = r.w;
    ev.height = r.h;
    ev.modifiers = current_overgrid_modifiers();
    ev.buttons_down = buttons_down;

    std::string pid = pw->plugin_id;
    int handled_ret = 0;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_widget_pointer_seh(pw->on_pointer_event, tile->id.c_str(), &ev, pw->user_data, &handled_ret, &exc_code);
    }
    if (!ok) {
        plugins_.report_runtime_fault(pid, format_cb_seh_reason("обработке указателя виджета", exc_code));
        return true;
    }
    if (handled_ret) {
        invalidate();
        if (cb_.on_anim_needed) cb_.on_anim_needed();
    }
    return true;
}

bool WidgetTileWindow::dispatch_plugin_wheel(float lx, float ly, float dx, float dy) {
    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind != TileKind::PluginWidget) return false;
    const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id);
    if (!pw || !pw->on_wheel) return false;

    std::string pid = pw->plugin_id;
    int handled_ret = 0;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_widget_wheel_seh(pw->on_wheel, tile->id.c_str(), lx, ly, dx, dy,
                                   current_overgrid_modifiers(), pw->user_data, &handled_ret, &exc_code);
    }
    if (!ok) {
        plugins_.report_runtime_fault(pid, format_cb_seh_reason("прокрутке колесом виджета", exc_code));
        return true;
    }
    if (handled_ret) {
        invalidate();
        if (cb_.on_anim_needed) cb_.on_anim_needed();
    }
    return handled_ret != 0;
}

int WidgetTileWindow::dispatch_plugin_key(OvergridKeyEventKind kind, uint32_t vk, uint32_t codepoint, bool is_repeat) {
    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind != TileKind::PluginWidget) return 0;
    const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id);
    if (!pw || !pw->on_key_event) return 0;

    OvergridKeyEvent ev{};
    ev.kind = kind;
    ev.vk_code = vk;
    ev.codepoint = codepoint;
    ev.modifiers = current_overgrid_modifiers();
    ev.is_repeat = is_repeat ? 1 : 0;

    std::string pid = pw->plugin_id;
    int handled_ret = 0;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_widget_key_seh(pw->on_key_event, tile->id.c_str(), &ev, pw->user_data, &handled_ret, &exc_code);
    }
    if (!ok) {
        plugins_.report_runtime_fault(pid, format_cb_seh_reason("обработке клавиши виджета", exc_code));
        return 0;
    }
    if (handled_ret) {
        invalidate();
        if (cb_.on_anim_needed) cb_.on_anim_needed();
    }
    return handled_ret;
}

// ============================================================================
// Sync & Rendering
// ============================================================================

void WidgetTileWindow::sync_state(int x, int y, int w, int h, float dpi_scale,
                                  bool is_open, float alpha, bool is_drag) {
    if (!hwnd_) return;

    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind == TileKind::Window || alpha <= 0.01f || w < 20 || h < 20) {
        if (notes_edit_) ShowWindow(notes_edit_, SW_HIDE);
        if (pointer_captured_) cancel_pointer_capture();
        if (has_widget_focus_) notify_plugin_focus(false);
        if (is_visible()) {
            hide();
            sync_embedded_surfaces();
        }
        return;
    }

    bool dpi_changed = std::fabs(dpi_scale_ - dpi_scale) > 0.001f;
    bool open_changed = (is_open_ != is_open);
    bool visual_changed = open_changed ||
                          (std::fabs(alpha_ - alpha) > 0.005f) ||
                          (is_drag_ != is_drag) ||
                          dpi_changed;
    bool geom_changed = (x != last_x_ || y != last_y_ || w != last_w_ || h != last_h_);
    bool size_changed = (w != last_w_ || h != last_h_);

    is_open_ = is_open;
    alpha_ = alpha;
    is_drag_ = is_drag;

    if (!is_open_) {
        if (pointer_captured_) cancel_pointer_capture();
        if (has_widget_focus_) notify_plugin_focus(false);
    }

    set_click_through(!is_open);

    // Synchronized GPU opacity for PluginWidget (modulates D2D UI + embedded DComp/SwapChain surfaces in 1 Commit)
    if (tile->kind == TileKind::PluginWidget) {
        set_root_opacity(alpha_);
    } else {
        set_root_opacity(1.0f);
    }

    if (geom_changed) {
        last_x_ = x;
        last_y_ = y;
        last_w_ = w;
        last_h_ = h;
        if (!size_changed && !dpi_changed && is_visible()) {
            // Pure translation: zero swapchain resize, instant DWM compositor move!
            SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            set_bounds(x, y, w, h, dpi_scale, nullptr);
        }
    }

    bool became_visible = false;
    if (!is_visible()) {
        show(false);
        visual_changed = true;
        became_visible = true;
    }

    if (tile->kind == TileKind::NotesWidget) {
        sync_notes_editor_layout(*tile);
    }

    if (!surfaces_.empty() && (dpi_changed || open_changed || became_visible || size_changed)) {
        sync_embedded_surfaces();
    }

    if (visual_changed || size_changed) {
        invalidate();
    }
}

void WidgetTileWindow::render_plugin_widget(ID2D1DeviceContext* dc, const TileItem& tile, RectF r) {
    const auto* w = plugins_.find_widget(tile.plugin_widget_type_id);
    if (!w || !w->on_render) {
        ui_draw::draw_text(dc, gpu_, "Виджет плагина неактивен\n(" + tile.plugin_widget_type_id + ")",
                           r.inset(12, 12), 12.0f, theme_.text_secondary, FontStyleKey::Regular,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        return;
    }

    plugin_draw_cache_.ensure_valid(gpu_.device_generation());
    PluginDrawBridge bridge{ dc, &gpu_, &theme_, &plugin_draw_cache_, r.x, r.y, false };
    float lx = (mouse_dip_.x > -5000.0f) ? (mouse_dip_.x - r.x) : -10000.0f;
    float ly = (mouse_dip_.y > -5000.0f) ? (mouse_dip_.y - r.y) : -10000.0f;
    OvergridDrawApi api = bridge.build_api(lx, ly, now_seconds());

    dc->PushAxisAlignedClip(r.d2d(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    DWORD exc_code = 0;
    std::string pid = w->plugin_id;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_widget_render_seh(w->on_render, tile.id.c_str(), r.w, r.h, &api, w->user_data, &exc_code);
    }
    // Always unwind any clip left open by the plugin so Direct2D state stays intact
    bridge.cleanup_clips();
    dc->PopAxisAlignedClip();

    if (!ok) {
        plugins_.report_runtime_fault(pid, format_cb_seh_reason("отрисовке виджета", exc_code));
        return;
    }

    if (bridge.requested_cursor.has_value()) {
        OvergridCursorKind next_cur = *bridge.requested_cursor;
        if (next_cur != plugin_cursor_) {
            plugin_cursor_ = next_cur;
            if (is_open_ && mouse_dip_.x > -5000.0f) {
                SetCursor(resolve_plugin_cursor());
            }
        }
    }

    bool prev = plugin_anim_requested_;
    plugin_anim_requested_ = bridge.anim_requested;
    if (plugin_anim_requested_ && !prev && cb_.on_anim_needed) {
        cb_.on_anim_needed();
    }
}

void WidgetTileWindow::on_render(ID2D1DeviceContext* dc, float W, float H) {
    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind == TileKind::Window || alpha_ <= 0.01f) return;

    RectF r{ 0.5f, 0.5f, std::max(1.0f, W - 1.0f), std::max(1.0f, H - 1.0f) };
    // PluginWidget uses hardware DirectComposition root_effect_group_ for unified HUD opacity,
    // so D2D card renders at 1.0f alpha (no double-dimming); built-in widgets use alpha_.
    float draw_alpha = (tile->kind == TileKind::PluginWidget) ? 1.0f : alpha_;
    ColorF border_col = is_drag_ ? theme_.accent_glow : theme_.border_subtle.with_alpha(theme_.border_subtle.a * draw_alpha);
    float border_w = is_drag_ ? 2.0f : 1.0f;

    ui_draw::fill_rounded_rect(dc, r, 12.0f, theme_.surface_card.with_alpha(theme_.surface_card.a * draw_alpha));

    // Punch transparent alpha=0 cutout holes for any visible z_below_widget_ui surfaces
    // so hardware video / 3D layers in surface_under_layer_ shine cleanly underneath plugin OSD!
    if (tile->kind == TileKind::PluginWidget && !surfaces_.empty()) {
        ComPtr<ID2D1SolidColorBrush> clear_br;
        for (const auto& s : surfaces_) {
            if (!s.visible || !s.z_below_widget_ui || s.kind == OVERGRID_SURFACE_CHILD_HWND) continue;
            if (s.local_w <= 0.5f || s.local_h <= 0.5f) continue;
            if (!clear_br) {
                dc->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f), &clear_br);
            }
            if (!clear_br) break;
            float hx = r.x + s.local_x;
            float hy = r.y + s.local_y;
            D2D1_RECT_F hrc = D2D1::RectF(hx, hy, hx + s.local_w, hy + s.local_h);
            dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
            if (s.corner_radius > 0.5f) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(hrc, s.corner_radius, s.corner_radius), clear_br.Get());
            } else {
                dc->FillRectangle(hrc, clear_br.Get());
            }
            dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        }
    }

    switch (tile->kind) {
        case TileKind::MediaWidget:
            widgets_.render_media(dc, gpu_, theme_, *tile, r, mouse_dip_, alpha_);
            break;
        case TileKind::TimerWidget:
            widgets_.render_timer(dc, gpu_, theme_, *tile, r, mouse_dip_, alpha_);
            break;
        case TileKind::NotesWidget:
            widgets_.render_notes_chrome(dc, gpu_, theme_, *tile, r, is_open_, alpha_);
            break;
        case TileKind::PluginWidget:
            render_plugin_widget(dc, *tile, r);
            break;
        default:
            break;
    }

    ui_draw::stroke_rounded_rect(dc, r, 12.0f, border_w, border_col);
}

// ============================================================================
// Win32 Message Routing (v3.1 + SDK v4 Rich Input)
// ============================================================================

LRESULT WidgetTileWindow::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    switch (msg) {
        case WM_MOUSEACTIVATE: {
            if (!is_open_) break;
            if (notes_edit_) {
                POINT pt{};
                GetCursorPos(&pt);
                HWND under = WindowFromPoint(pt);
                if (under == notes_edit_) {
                    if (cb_.on_activated) cb_.on_activated(tile_id_);
                    handled = true;
                    return MA_ACTIVATE;
                }
            }
            if (const auto* tile = cfg_.active_board().find_tile(tile_id_); tile && tile->kind == TileKind::PluginWidget) {
                if (const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id); pw && pw->on_key_event) {
                    if (cb_.on_activated) cb_.on_activated(tile_id_);
                    handled = true;
                    return MA_ACTIVATE;
                }
            }
            handled = true;
            return MA_NOACTIVATE;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wparam) != WA_INACTIVE && is_open_ && cb_.on_activated) {
                cb_.on_activated(tile_id_);
            }
            break;
        }
        case WM_SETFOCUS: {
            if (is_open_) notify_plugin_focus(true);
            break;
        }
        case WM_KILLFOCUS: {
            notify_plugin_focus(false);
            break;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lparam) == HTCLIENT && is_open_) {
                if (const auto* tile = cfg_.active_board().find_tile(tile_id_); tile && tile->kind == TileKind::PluginWidget) {
                    SetCursor(resolve_plugin_cursor());
                    handled = true;
                    return TRUE;
                }
            }
            break;
        }
        case WM_CTLCOLOREDIT: {
            handled = true;
            HDC hdc = reinterpret_cast<HDC>(wparam);
            SetTextColor(hdc, RGB(240, 240, 240));
            SetBkColor(hdc, RGB(35, 35, 35));
            return reinterpret_cast<LRESULT>(notes_bg_brush_);
        }
        case WM_COMMAND: {
            if (HIWORD(wparam) == EN_CHANGE && LOWORD(wparam) == kNotesCtrlId && !suppress_edit_events_ && notes_edit_) {
                int len = GetWindowTextLengthW(notes_edit_);
                std::wstring buf(static_cast<size_t>(len + 1), L'\0');
                int copied = GetWindowTextW(notes_edit_, buf.data(), len + 1);
                buf.resize(static_cast<size_t>(std::max(0, copied)));
                if (auto* tile = cfg_.active_board().find_tile(tile_id_)) {
                    tile->notes_text = wide_to_utf8(buf);
                    if (cb_.on_notes_changed) cb_.on_notes_changed();
                }
                handled = true;
                return 0;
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
            if (auto* tile = cfg_.active_board().find_tile(tile_id_)) {
                RectF r{ 0.5f, 0.5f, std::max(1.0f, dip_width() - 1.0f), std::max(1.0f, dip_height() - 1.0f) };
                if (tile->kind == TileKind::PluginWidget) {
                    bool dispatched_v4 = dispatch_plugin_pointer(
                        OVERGRID_POINTER_MOVE, OVERGRID_BTN_NONE,
                        mouse_dip_.x - r.x, mouse_dip_.y - r.y,
                        buttons_mask_from_wparam(wparam));
                    if (!dispatched_v4) {
                        // Legacy v3.1 plugin widget: keep hover redraw behavior
                        invalidate();
                        if (cb_.on_anim_needed) cb_.on_anim_needed();
                    }
                } else {
                    bool dragged = (tile->kind == TileKind::MediaWidget) && widgets_.handle_mouse_move(*tile, r, mouse_dip_);
                    int hid = widgets_.hit_test_hover_id(*tile, r, mouse_dip_);
                    if (dragged || hid != last_hover_id_) {
                        last_hover_id_ = hid;
                        invalidate();
                    }
                }
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            handled = true;
            tracking_mouse_ = false;
            mouse_dip_ = { -10000.0f, -10000.0f };
            plugin_cursor_ = OVERGRID_CURSOR_ARROW;
            if (auto* tile = cfg_.active_board().find_tile(tile_id_); tile && tile->kind == TileKind::PluginWidget) {
                bool dispatched_v4 = dispatch_plugin_pointer(
                    OVERGRID_POINTER_LEAVE, OVERGRID_BTN_NONE,
                    -10000.0f, -10000.0f, 0);
                if (!dispatched_v4) {
                    invalidate();
                    if (cb_.on_anim_needed) cb_.on_anim_needed();
                }
            } else if (last_hover_id_ != 0) {
                last_hover_id_ = 0;
                invalidate();
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!is_open_) break;
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (cb_.on_activated) cb_.on_activated(tile_id_);
            if (auto* tile = cfg_.active_board().find_tile(tile_id_)) {
                RectF r{ 0.5f, 0.5f, std::max(1.0f, dip_width() - 1.0f), std::max(1.0f, dip_height() - 1.0f) };
                if (tile->kind == TileKind::MediaWidget || tile->kind == TileKind::TimerWidget) {
                    if (widgets_.handle_mouse_down(*tile, r, mouse_dip_)) {
                        if (tile->kind == TileKind::MediaWidget) SetCapture(hwnd_);
                        invalidate();
                    }
                } else if (tile->kind == TileKind::PluginWidget) {
                    if (const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id)) {
                        if (pw->on_key_event) {
                            SetForegroundWindow(hwnd_);
                            SetFocus(hwnd_);
                        }
                        if (pw->on_pointer_event) {
                            dispatch_plugin_pointer(
                                OVERGRID_POINTER_DOWN, OVERGRID_BTN_LEFT,
                                mouse_dip_.x - r.x, mouse_dip_.y - r.y,
                                buttons_mask_from_wparam(wparam) | (1u << OVERGRID_BTN_LEFT));
                        } else if (pw->on_click) {
                            std::string pid = pw->plugin_id;
                            int handled_click = 0;
                            DWORD exc_code = 0;
                            bool ok = true;
                            {
                                crash_guard::PluginCallScope scope(pid.c_str());
                                ok = call_widget_click_seh(pw->on_click, tile->id.c_str(),
                                                           mouse_dip_.x - r.x, mouse_dip_.y - r.y,
                                                           r.w, r.h, pw->user_data, &handled_click, &exc_code);
                            }
                            if (!ok) {
                                plugins_.report_runtime_fault(pid, format_cb_seh_reason("клике по виджету", exc_code));
                            } else if (handled_click) {
                                invalidate();
                            }
                        }
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            if (!is_open_) break;
            handled = true;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            if (cb_.on_activated) cb_.on_activated(tile_id_);
            if (dispatch_plugin_pointer(
                    OVERGRID_POINTER_DOUBLE_CLICK, OVERGRID_BTN_LEFT,
                    mouse_dip_.x - 0.5f, mouse_dip_.y - 0.5f,
                    buttons_mask_from_wparam(wparam) | (1u << OVERGRID_BTN_LEFT))) {
                return 0;
            }
            return handle_message(WM_LBUTTONDOWN, wparam, lparam, handled);
        }
        case WM_LBUTTONUP: {
            widgets_.handle_mouse_up();
            if (is_open_) {
                mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                               static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
                if (dispatch_plugin_pointer(OVERGRID_POINTER_UP, OVERGRID_BTN_LEFT,
                                            mouse_dip_.x - 0.5f, mouse_dip_.y - 0.5f,
                                            buttons_mask_from_wparam(wparam))) {
                    handled = true;
                }
            }
            if (!pointer_captured_ && GetCapture() == hwnd_) {
                ReleaseCapture();
            }
            if (handled) return 0;
            break;
        }
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP: {
            if (!is_open_) break;
            mouse_dip_ = { static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_,
                           static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_ };
            OvergridPointerEventKind kind = OVERGRID_POINTER_DOWN;
            OvergridMouseButton btn = OVERGRID_BTN_NONE;
            switch (msg) {
                case WM_RBUTTONDOWN: kind = OVERGRID_POINTER_DOWN; btn = OVERGRID_BTN_RIGHT; break;
                case WM_RBUTTONUP:   kind = OVERGRID_POINTER_UP;   btn = OVERGRID_BTN_RIGHT; break;
                case WM_MBUTTONDOWN: kind = OVERGRID_POINTER_DOWN; btn = OVERGRID_BTN_MIDDLE; break;
                case WM_MBUTTONUP:   kind = OVERGRID_POINTER_UP;   btn = OVERGRID_BTN_MIDDLE; break;
                case WM_XBUTTONDOWN: kind = OVERGRID_POINTER_DOWN; btn = (GET_XBUTTON_WPARAM(wparam) == XBUTTON1) ? OVERGRID_BTN_X1 : OVERGRID_BTN_X2; break;
                case WM_XBUTTONUP:   kind = OVERGRID_POINTER_UP;   btn = (GET_XBUTTON_WPARAM(wparam) == XBUTTON1) ? OVERGRID_BTN_X1 : OVERGRID_BTN_X2; break;
            }
            if (kind == OVERGRID_POINTER_DOWN && cb_.on_activated) cb_.on_activated(tile_id_);
            if (dispatch_plugin_pointer(kind, btn, mouse_dip_.x - 0.5f, mouse_dip_.y - 0.5f,
                                        buttons_mask_from_wparam(wparam))) {
                handled = true;
                return (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP) ? TRUE : 0;
            }
            break;
        }
        case WM_CAPTURECHANGED: {
            widgets_.handle_mouse_up();
            if (pointer_captured_) {
                pointer_captured_ = false;
                dispatch_plugin_pointer(OVERGRID_POINTER_CANCEL, OVERGRID_BTN_NONE,
                                        mouse_dip_.x - 0.5f, mouse_dip_.y - 0.5f, 0);
            }
            break;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            if (!is_open_) break;
            POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            ScreenToClient(hwnd_, &pt);
            float lx = static_cast<float>(pt.x) / dpi_scale_ - 0.5f;
            float ly = static_cast<float>(pt.y) / dpi_scale_ - 0.5f;
            float steps = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / static_cast<float>(WHEEL_DELTA);
            float dx = (msg == WM_MOUSEHWHEEL) ? steps : 0.0f;
            float dy = (msg == WM_MOUSEWHEEL) ? steps : 0.0f;
            if (dispatch_plugin_wheel(lx, ly, dx, dy)) {
                handled = true;
                return 0;
            }
            break;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (!is_open_) break;
            bool is_rep = ((lparam & (1 << 30)) != 0);
            int res = dispatch_plugin_key(OVERGRID_KEY_DOWN, static_cast<uint32_t>(wparam), 0, is_rep);
            if (res) {
                handled = true;
                return 0;
            }
            if (wparam == VK_ESCAPE) {
                if (pointer_captured_) {
                    cancel_pointer_capture();
                    handled = true;
                    return 0;
                }
                if (cb_.on_escape_unhandled) {
                    cb_.on_escape_unhandled(tile_id_);
                    handled = true;
                    return 0;
                }
            }
            break;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (!is_open_) break;
            if (dispatch_plugin_key(OVERGRID_KEY_UP, static_cast<uint32_t>(wparam), 0, false)) {
                handled = true;
                return 0;
            }
            break;
        }
        case WM_CHAR: {
            if (!is_open_) break;
            uint32_t ch = static_cast<uint32_t>(wparam);
            static thread_local uint32_t pending_high_surrogate = 0;
            if (ch >= 0xD800u && ch <= 0xDBFFu) {
                pending_high_surrogate = ch;
                handled = true;
                return 0;
            }
            uint32_t cp = ch;
            if (ch >= 0xDC00u && ch <= 0xDFFFu && pending_high_surrogate != 0) {
                cp = 0x10000u + (((pending_high_surrogate - 0xD800u) << 10) | (ch - 0xDC00u));
                pending_high_surrogate = 0;
            } else {
                pending_high_surrogate = 0;
            }
            if (dispatch_plugin_key(OVERGRID_KEY_CHAR, 0, cp, ((lparam & (1 << 30)) != 0))) {
                handled = true;
                return 0;
            }
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
