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

std::string format_cb_seh_reason(const char* what, DWORD code) {
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "Сбой в %s (0x%08lX)", what, static_cast<unsigned long>(code));
    return buf;
}

} // namespace

WidgetTileWindow::WidgetTileWindow(GpuContext& gpu, OverlayConfig& cfg, ThemePalette& theme,
                                   PluginManager& plugins, BuiltinWidgets& widgets,
                                   std::string tile_id, Callbacks cb)
    : DCompWindow(gpu), cfg_(cfg), theme_(theme), plugins_(plugins), widgets_(widgets),
      tile_id_(std::move(tile_id)), cb_(std::move(cb)) {}

WidgetTileWindow::~WidgetTileWindow() {
    destroy_notes_editor();
    if (notes_font_) DeleteObject(notes_font_);
    if (notes_bg_brush_) DeleteObject(notes_bg_brush_);
}

bool WidgetTileWindow::create(HINSTANCE hinst) {
    hinst_ = hinst;
    notes_font_ = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    notes_bg_brush_ = CreateSolidBrush(RGB(35, 35, 35));
    return create_window(
        hinst,
        L"OvergridNativeWidgetTile",
        L"Overgrid Widget",
        WS_POPUP | WS_CLIPCHILDREN,
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        -32000, -32000, 120, 90);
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

void WidgetTileWindow::sync_state(int x, int y, int w, int h, float dpi_scale,
                                  bool is_open, float alpha, bool is_drag) {
    if (!hwnd_) return;

    const auto* tile = cfg_.active_board().find_tile(tile_id_);
    if (!tile || tile->kind == TileKind::Window || alpha <= 0.01f || w < 20 || h < 20) {
        if (notes_edit_) ShowWindow(notes_edit_, SW_HIDE);
        if (is_visible()) hide();
        return;
    }

    bool visual_changed = (is_open_ != is_open) ||
                          (std::fabs(alpha_ - alpha) > 0.005f) ||
                          (is_drag_ != is_drag) ||
                          (std::fabs(dpi_scale_ - dpi_scale) > 0.001f);
    bool geom_changed = (x != last_x_ || y != last_y_ || w != last_w_ || h != last_h_);
    bool size_changed = (w != last_w_ || h != last_h_);

    is_open_ = is_open;
    alpha_ = alpha;
    is_drag_ = is_drag;

    set_click_through(!is_open);

    if (geom_changed) {
        last_x_ = x;
        last_y_ = y;
        last_w_ = w;
        last_h_ = h;
        if (!size_changed && std::fabs(dpi_scale_ - dpi_scale) <= 0.001f && is_visible()) {
            // Pure translation: zero swapchain resize, instant DWM compositor move!
            SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            set_bounds(x, y, w, h, dpi_scale, nullptr);
        }
    }

    if (!is_visible()) {
        show(false);
        visual_changed = true;
    }

    if (tile->kind == TileKind::NotesWidget) {
        sync_notes_editor_layout(*tile);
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
    dc->PopAxisAlignedClip();

    if (!ok) {
        plugins_.report_runtime_fault(pid, format_cb_seh_reason("отрисовке виджета", exc_code));
        return;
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
    ColorF border_col = is_drag_ ? theme_.accent_glow : theme_.border_subtle.with_alpha(theme_.border_subtle.a * alpha_);
    float border_w = is_drag_ ? 2.0f : 1.0f;

    ui_draw::fill_rounded_rect(dc, r, 12.0f, theme_.surface_card.with_alpha(theme_.surface_card.a * alpha_));
    ui_draw::stroke_rounded_rect(dc, r, 12.0f, border_w, border_col);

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
}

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
            handled = true;
            return MA_NOACTIVATE;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wparam) != WA_INACTIVE && is_open_ && cb_.on_activated) {
                cb_.on_activated(tile_id_);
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
                    invalidate();
                    if (cb_.on_anim_needed) cb_.on_anim_needed();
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
            if (auto* tile = cfg_.active_board().find_tile(tile_id_); tile && tile->kind == TileKind::PluginWidget) {
                invalidate();
                if (cb_.on_anim_needed) cb_.on_anim_needed();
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
                    if (const auto* pw = plugins_.find_widget(tile->plugin_widget_type_id); pw && pw->on_click) {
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
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            widgets_.handle_mouse_up();
            if (GetCapture() == hwnd_) ReleaseCapture();
            break;
        }
    }
    return DCompWindow::handle_message(msg, wparam, lparam, handled);
}

} // namespace overgrid
