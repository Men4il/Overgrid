#include "app.hpp"
#include "core/crash_guard.hpp"
#include "core/uri_protocol.hpp"
#include "core/version.hpp"
#include "dock/window_enumerator.hpp"
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace overgrid {

namespace {
enum TrayCmd : UINT {
    CMD_TOGGLE = 3001,
    CMD_PLUGINS = 3002,
    CMD_BRING_IN = 3003,
    CMD_RESET_GRID = 3004,
    CMD_EXIT = 3005,
    CMD_CHECK_UPDATE = 3006,
    CMD_PLUGIN_BASE = 3100
};

bool call_tray_plugin_seh(OvergridSimpleActionFn fn, void* ud, DWORD* exc_code_out) {
    __try {
        fn(ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}
} // namespace

AppController::AppController(HINSTANCE hinst, bool safe_mode, HANDLE activate_event,
                             std::string updated_from_version,
                             std::string startup_uri)
    : hinst_(hinst),
      safe_mode_(safe_mode),
      activate_event_(activate_event),
      updated_from_version_(std::move(updated_from_version)),
      startup_uri_(std::move(startup_uri)) {}

AppController::~AppController() {
    shutdown_cleanly();
}

bool AppController::initialize() {
    ui_thread_id_ = GetCurrentThreadId();
    if (!gpu_.initialize()) {
        MessageBoxW(nullptr, L"Не удалось инициализировать Direct3D 11 / DirectComposition.", L"Overgrid", MB_ICONERROR);
        return false;
    }

    gpu_.set_device_lifecycle_callbacks(
        [this] {
            if (hooks_.has_subscribers(OVERGRID_HOOK_GPU_DEVICE_LOST)) {
                hooks_.invoke(OVERGRID_HOOK_GPU_DEVICE_LOST, nullptr);
            }
        },
        [this] {
            if (hooks_.has_subscribers(OVERGRID_HOOK_GPU_DEVICE_RESTORED)) {
                hooks_.invoke(OVERGRID_HOOK_GPU_DEVICE_RESTORED, nullptr);
            }
        });

    cfg_ = config_store_.load();
    monitors_.refresh();
    uri_protocol::register_current_exe();

    plugin_store_ = std::make_unique<PluginStore>([this](const PluginStoreEvent& ev) {
        {
            std::lock_guard lock(plugin_store_ev_mu_);
            pending_plugin_store_events_.push_back(ev);
        }
        if (overlay_ && overlay_->hwnd()) {
            PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgPluginStoreEvent, 0, 0);
        }
    });

    plugins_ = std::make_unique<PluginManager>(safe_mode_, theme_, hooks_, PluginManager::HostCallbacks{
        .show_notification = [this](const std::string& t, const std::string& m, const std::string& ic) {
            show_notification(t, m, ic);
        },
        .on_ui_refresh = [this] {
            if (overlay_) overlay_->invalidate();
            invalidate_widget_windows();
            if (chrome_) chrome_->invalidate();
            if (dock_bar_) dock_bar_->invalidate();
            if (toast_) toast_->invalidate();
            update_animation_timer_state();
        },
        .on_state_changed = [this] {
            cfg_.plugins.enabled_ids = plugins_->enabled_ids();
            cfg_.plugins.priority_order = plugins_->priority_order();
            config_store_.save_async(cfg_);
            if (dock_bar_) dock_bar_->update_placement(is_open_);
            raise_top_chrome();
        },
        .on_resize_tile = [this](const std::string& tile_id, double width_dip, double height_dip) {
            if (shutting_down_ || !overlay_) return;
            auto& board = cfg_.active_board();
            auto* tile = board.find_tile(tile_id);
            if (!tile) return;
            double nw = std::round(std::clamp(width_dip, 140.0, 1600.0));
            double nh = std::round(std::clamp(height_dip, 80.0, 1000.0));
            if (!tile->is_free_positioned) {
                detach_grid_tile(*tile, false);
            }
            tile->custom_width = nw;
            tile->custom_height = nh;
            double cx = tile->free_x, cy = tile->free_y;
            clamp_free_position(*tile, tile->free_x, tile->free_y, nw, nh, cx, cy, true);
            tile->free_x = cx;
            tile->free_y = cy;
            tile->z_index = ++z_counter_;
            config_store_.save_async(cfg_);
            sync_all_windows(true, false);
            render_dirty_windows();
        },
        .on_plugin_enabled = [this](const std::string& plugin_id) {
            if (!shutting_down_) {
                notify_plugin_tiles_on_enable(plugin_id);
            }
        },
        .on_plugin_unloading = [this](const std::string& plugin_id) {
            cleanup_plugin_runtime_resources(plugin_id);
        },
        .on_attach_tile_surface = [this](const std::string& plugin_id, const std::string& tile_id, const OvergridSurfaceDesc& desc) -> uint64_t {
            if (shutting_down_) return 0;
            auto it = widget_windows_.find(tile_id);
            if (it == widget_windows_.end()) {
                sync_widget_windows(false);
                it = widget_windows_.find(tile_id);
            }
            if (it == widget_windows_.end() || !it->second) return 0;
            uint64_t sid = next_surface_id_++;
            if (!it->second->attach_surface(sid, plugin_id, desc)) return 0;
            surface_to_tile_[sid] = tile_id;
            return sid;
        },
        .on_update_tile_surface_rect = [this](uint64_t sid, float x, float y, float w, float h, float r, bool vis) {
            if (shutting_down_) return;
            auto sit = surface_to_tile_.find(sid);
            if (sit == surface_to_tile_.end()) return;
            if (auto wit = widget_windows_.find(sit->second); wit != widget_windows_.end() && wit->second) {
                wit->second->update_surface_rect(sid, x, y, w, h, r, vis);
            }
        },
        .on_detach_tile_surface = [this](uint64_t sid) {
            auto sit = surface_to_tile_.find(sid);
            if (sit == surface_to_tile_.end()) return;
            std::string tid = sit->second;
            surface_to_tile_.erase(sit);
            if (auto wit = widget_windows_.find(tid); wit != widget_windows_.end() && wit->second) {
                wit->second->detach_surface(sid);
            }
        },
        .on_set_pointer_capture = [this](const std::string& tile_id, bool capture) {
            if (shutting_down_) return;
            if (auto it = widget_windows_.find(tile_id); it != widget_windows_.end() && it->second) {
                it->second->set_plugin_pointer_capture(capture);
            }
        },
        .on_request_widget_focus = [this](const std::string& tile_id, bool focus) {
            if (shutting_down_) return;
            if (focus) clear_widget_focus();
            if (auto it = widget_windows_.find(tile_id); it != widget_windows_.end() && it->second) {
                it->second->set_plugin_focus(focus);
            }
        },
        .on_invalidate_tile = [this](const std::string& tile_id) {
            if (shutting_down_) return;
            if (auto it = widget_windows_.find(tile_id); it != widget_windows_.end() && it->second) {
                it->second->invalidate();
                if (overlay_ && overlay_->hwnd()) {
                    PostMessageW(overlay_->hwnd(), WM_NULL, 0, 0);
                }
            }
        },
        .on_set_tile_fullscreen = [this](const std::string& tile_id, bool fullscreen) {
            if (!shutting_down_) {
                set_tile_fullscreen(tile_id, fullscreen);
            }
        },
        .on_get_host_env = [this](OvergridHostEnvV4& out_env) -> bool {
            auto mon = monitors_.get(cfg_.monitor_index);
            out_env.struct_size = sizeof(OvergridHostEnvV4);
            out_env.is_overlay_open = is_open_ ? 1 : 0;
            out_env.dock_edge = static_cast<OvergridDockEdge>(cfg_.dock_bar_edge);
            out_env.dpi_scale = mon.dpi_scale;
            out_env.safe_zone_right_dip = 88.0f;
            out_env.safe_zone_top_dip = 36.0f;
            out_env.monitor_left = mon.bounds.left;
            out_env.monitor_top = mon.bounds.top;
            out_env.monitor_width = mon.bounds.right - mon.bounds.left;
            out_env.monitor_height = mon.bounds.bottom - mon.bounds.top;
            return true;
        },
        .on_get_tile_snapshot = [this](const std::string& tile_id, OvergridTileSnapshot& out_snap) -> bool {
            if (const auto* t = find_tile_any_board(tile_id)) {
                out_snap = build_tile_snapshot(*t);
                return true;
            }
            return false;
        },
        .on_get_tile_state_json = [this](const std::string& plugin_id, const std::string& tile_id, char* out_buf, size_t buf_size) -> size_t {
            const auto* t = find_tile_any_board(tile_id);
            if (!t) return 0;
            auto it = t->plugin_state.find(plugin_id);
            if (it == t->plugin_state.end() || it->second.empty()) return 0;
            const std::string& val = it->second;
            if (out_buf && buf_size > 0) {
                size_t copy_len = std::min(val.size(), buf_size - 1);
                std::memcpy(out_buf, val.data(), copy_len);
                out_buf[copy_len] = '\0';
            }
            return val.size();
        },
        .on_set_tile_state_json = [this](const std::string& plugin_id, const std::string& tile_id, const std::string& json_utf8) {
            if (shutting_down_) return;
            auto* t = find_tile_any_board(tile_id);
            if (!t) return;
            if (json_utf8.empty()) {
                t->plugin_state.erase(plugin_id);
            } else {
                t->plugin_state[plugin_id] = json_utf8;
            }
            config_store_.save_async(cfg_);
        },
        .on_evict_cached_image = [this](uint64_t cache_key) {
            for (auto& [_, w] : widget_windows_) {
                if (w) w->evict_cached_image(cache_key);
            }
            if (dock_bar_) dock_bar_->evict_cached_image(cache_key);
        },
        .on_get_shared_gpu_context = [this](OvergridGpuContextV4& out_gpu) -> bool {
            if (!gpu_.d3d_device() || !gpu_.dcomp_device() || !gpu_.dwrite_factory()) return false;
            out_gpu.struct_size = sizeof(OvergridGpuContextV4);
            out_gpu.d3d11_device = gpu_.d3d_device();
            out_gpu.dcomp_device = gpu_.dcomp_device();
            out_gpu.dwrite_factory = gpu_.dwrite_factory();
            return true;
        },
        .on_show_context_menu = [this](const std::string& plugin_id, const std::string& tile_id, float lx, float ly,
                                       std::vector<PluginMenuItem> items, OvergridMenuSelectFn on_select, void* user_data) {
            if (shutting_down_ || !context_menu_ || !is_open_ || items.empty()) return;
            auto mon = monitors_.get(cfg_.monitor_index);
            POINT screen_pt{};
            if (!tile_id.empty()) {
                if (auto it = widget_windows_.find(tile_id); it != widget_windows_.end() && it->second && it->second->hwnd()) {
                    RECT rc{};
                    if (GetWindowRect(it->second->hwnd(), &rc)) {
                        screen_pt.x = rc.left + static_cast<LONG>(std::lround((0.5f + lx) * mon.dpi_scale));
                        screen_pt.y = rc.top + static_cast<LONG>(std::lround((0.5f + ly) * mon.dpi_scale));
                    } else {
                        GetCursorPos(&screen_pt);
                    }
                } else {
                    GetCursorPos(&screen_pt);
                }
            } else {
                GetCursorPos(&screen_pt);
            }
            context_menu_->open(
                mon, screen_pt, plugin_id, std::move(items),
                [this, plugin_id, on_select, user_data](int item_id) {
                    if (plugins_ && on_select) {
                        plugins_->invoke_menu_select_safe(plugin_id, on_select, item_id, user_data);
                    }
                },
                [this] { raise_top_chrome(); });
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_register_hotkey = [this](const std::string& plugin_id, const OvergridHotkeyDescV4& desc) -> bool {
            return register_plugin_hotkey(plugin_id, desc);
        },
        .on_register_popup_window = [this](const std::string& plugin_id, HWND popup_hwnd) -> bool {
            return register_plugin_popup(plugin_id, popup_hwnd);
        },
        .on_unregister_popup_window = [this](const std::string& plugin_id, HWND popup_hwnd) {
            unregister_plugin_popup(plugin_id, popup_hwnd);
        },
        .on_get_popup_owner_hwnd = [this]() -> HWND {
            return popup_owner_hwnd_;
        }
    });

    widgets_ = std::make_unique<BuiltinWidgets>(audio_, BuiltinWidgets::Callbacks{
        .on_save_requested = [this] { config_store_.save_async(cfg_); },
        .on_notify = [this](const std::string& t, const std::string& m) { show_notification(t, m, "⏱"); },
        .on_redraw = [this] {
            if (overlay_) overlay_->invalidate();
            invalidate_widget_windows();
            update_animation_timer_state();
        }
    });

    dock_ = std::make_unique<WindowDockManager>(hinst_, monitors_, hooks_, WindowDockManager::Callbacks{
        .on_window_closed = [this](const std::string& tile_id) {
            if (auto* t = cfg_.active_board().find_tile(tile_id)) {
                t->window_handle = nullptr;
                sync_tile_chrome();
                if (overlay_) overlay_->invalidate();
            }
        },
        .on_window_activated = [this](const std::string& tile_id) {
            if (!is_open_ || shutting_down_) return;
            // Ignore focus bounces right after adding/rebinding a tile or closing TilePickerPopup
            // so an older window never steals Z-order from a newly added cell or widget!
            if (now_seconds() >= suppress_fg_z_bump_until_) {
                if (auto* t = cfg_.active_board().find_tile(tile_id)) {
                    t->z_index = ++z_counter_;
                }
            }
            POINT pt{};
            if (dock_bar_ && dock_bar_->is_drawer_open() && GetCursorPos(&pt) && !dock_bar_->contains_screen_point(pt.x, pt.y)) {
                dock_bar_->close_drawer();
            }
            sync_tile_chrome();
            raise_top_chrome();
        },
        .on_external_foreground_changed = [this](HWND hwnd) {
            if (!shutting_down_) remember_external_foreground(hwnd);
        },
        .on_needs_zorder_sync = [this] {
            if (!is_open_ || shutting_down_) return;
            raise_top_chrome();
        },
        .on_scaled_changed = [this](const std::string&, bool) {
            if (overlay_) overlay_->invalidate();
        },
        .get_tile_snapshot = [this](const std::string& id) {
            return build_tile_snapshot_by_id(id);
        },
        .on_needs_settle = [this] {
            schedule_dock_settle(100);
        }
    });
    dock_->set_active_board(cfg_.active_board().id);

    input_hook_ = std::make_unique<GlobalInputHook>(GlobalInputHook::Callbacks{
        .can_intercept_space = [this]() {
            if (!is_open_ || shutting_down_) return false;
            if (dock_bar_ && (dock_bar_->is_recording_hotkey() || dock_bar_->is_typing_search())) return false;
            if (picker_ && picker_->is_open()) return false;
            if (plugin_mgr_ui_ && plugin_mgr_ui_->is_open()) return false;
            if (board_name_ui_ && board_name_ui_->is_open()) return false;
            if (is_plugin_popup_foreground()) return false;
            return true;
        },
        .try_start_drag = [this](int sx, int sy) { return on_space_drag_start(sx, sy); },
        .on_drag_move = [this](int sx, int sy) { on_space_drag_move(sx, sy); },
        .on_drag_end = [this] { on_space_drag_end(); },
        .on_mouse_move = [this](int sx, int sy) {
            pending_hover_mx_ = sx;
            pending_hover_my_ = sy;
            hover_move_pending_ = true;
            if (!hover_move_posted_ && overlay_ && overlay_->hwnd()) {
                hover_move_posted_ = true;
                PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgGlobalMouseMove, 0, 0);
            }
        },
        .on_mouse_down = [this](int sx, int sy) {
            if (context_menu_ && context_menu_->is_open() && !context_menu_->contains_screen_point(sx, sy)) {
                context_menu_->close_menu();
                update_animation_timer_state();
            }
            if (picker_ && picker_->is_open() && !picker_->contains_screen_point(sx, sy)) {
                picker_->close_picker(true);
                update_animation_timer_state();
                return true;
            }
            return false;
        },
        .on_alt_changed = [this](bool alt_down) {
            if (chrome_) chrome_->set_alt_held(alt_down);
        }
    });

    overlay_ = std::make_unique<OverlayWindow>(gpu_, cfg_, theme_, *plugins_, *widgets_, OverlayWindow::Callbacks{
        .on_empty_cell_click = [this](int r, int c) { open_picker_for_cell(r, c); },
        .on_board_double_click = [this](float fx, float fy) { open_picker_for_free(PointF{ fx, fy }); },
        .on_backdrop_click = [this] {
            if (context_menu_ && context_menu_->is_open()) context_menu_->close_menu();
            if (picker_ && picker_->is_open()) picker_->close_picker(true);
            if (bubble_ && bubble_->is_open()) bubble_->close_bubble(false);
            if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
            clear_widget_focus();
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_overlay_activated = [this] {
            raise_top_chrome();
        },
        .on_rebind_window_click = [this](const std::string& tid) { open_rebind_picker(tid); },
        .on_splitter_dragged = [this] {
            sync_all_windows(false, true);
        },
        .on_splitter_drag_end = [this] {
            config_store_.save_async(cfg_);
            sync_all_windows(true, false);
        },
        .on_notes_changed = [this] { config_store_.save_async(cfg_); },
        .on_display_changed = [this] {
            monitors_.refresh();
            apply_monitor_bounds();
            sync_all_windows(true);
        },
        .on_hotkey = [this](int id) {
            if (id == kHotkeyToggle) toggle_overlay();
            else if (id == kHotkeyCapture) capture_focused_window();
            else {
                for (const auto& hk : plugin_hotkeys_) {
                    if (hk.win_id == id) {
                        std::string pid = hk.plugin_id;
                        auto fn = hk.on_trigger;
                        void* ud = hk.user_data;
                        if (plugins_ && fn) {
                            plugins_->invoke_hotkey_safe(pid, fn, ud);
                        }
                        break;
                    }
                }
            }
        },
        .on_tray_event = [this](UINT ev) {
            if (ev == WM_LBUTTONDBLCLK) toggle_overlay();
            else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) show_tray_menu();
        },
        .on_audio_changed = [this] {
            if (overlay_) overlay_->invalidate();
            invalidate_widget_windows();
        },
        .on_drag_move_tick = [this] {
            process_pending_drag_move();
        },
        .on_global_mouse_move_tick = [this] {
            process_pending_global_mouse_move();
        },
        .on_update_event = [this] {
            process_update_events();
        },
        .on_plugin_store_event = [this] {
            process_plugin_store_events();
        },
        .on_deferred_startup = [this] {
            complete_deferred_startup();
        },
        .on_uri_received = [this](const std::string& uri) {
            handle_overgrid_uri(uri);
        },
        .on_key_down = [this](WPARAM vk) {
            if (vk == VK_ESCAPE) {
                if (context_menu_ && context_menu_->is_open()) context_menu_->close_menu();
                else if (fullscreen_tile_id_) {
                    std::string fid = *fullscreen_tile_id_;
                    set_tile_fullscreen(fid, false);
                }
                else if (bubble_ && bubble_->is_open()) bubble_->close_bubble();
                else if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
                update_animation_timer_state();
            }
        },
        .on_sync_zorder = [this] {
            raise_top_chrome();
        },
        .on_session_ending = [this] { shutdown_cleanly(); }
    });

    chrome_ = std::make_unique<TileChromeWindow>(gpu_, theme_, TileChromeWindow::Callbacks{
        .on_gear_click = [this](const std::string& tid, POINT anchor_px) {
            if (!bubble_) return;
            if (bubble_->is_open_for_tile(tid)) {
                bubble_->close_bubble(false);
                update_animation_timer_state();
                return;
            }
            auto& board = cfg_.active_board();
            auto* tile = board.find_tile(tid);
            if (!tile) return;
            RectF tr = overlay_->compute_tile_rect_dip(*tile);
            bubble_->open_for_tile(board, *tile, tr.w, tr.h, cfg_.hidden_opacity, monitors_.get(cfg_.monitor_index), anchor_px, {
                .on_changed = [this] {
                    config_store_.save_async(cfg_);
                    if (dock_bar_) dock_bar_->invalidate();
                    sync_plugin_tile_visibility();
                    if (!is_open_) sync_all_windows(true);
                },
                .on_anchor_changed = [this, tid] {
                    auto& b = cfg_.active_board();
                    if (auto* t = b.find_tile(tid); t && b.is_tile_anchored(*t) && t->is_free_positioned) {
                        RectF tr2 = overlay_->compute_tile_rect_dip(*t);
                        double ox, oy;
                        clamp_free_position(*t, t->free_x, t->free_y, tr2.w, tr2.h, ox, oy);
                        t->free_x = ox; t->free_y = oy;
                    }
                    config_store_.save_async(cfg_);
                    sync_all_windows(true);
                },
                .on_size_changed = [this] {
                    config_store_.save_async(cfg_);
                    overlay_->sync_notes_editors();
                    sync_all_windows(true);
                },
                .on_snap_to_grid = [this, tid] {
                    auto& b = cfg_.active_board();
                    auto* t = b.find_tile(tid);
                    if (!t) return;
                    auto slot = grid_layout::can_place(b, t->row, t->col, 1, 1, t->id)
                        ? std::make_optional(std::make_pair(t->row, t->col))
                        : grid_layout::find_first_free_cell(b);
                    if (!slot) {
                        show_notification("Сетка заполнена", "Увеличьте размер сетки", "⚠");
                        return;
                    }
                    t->is_free_positioned = false;
                    t->row = slot->first; t->col = slot->second;
                    t->row_span = 1; t->col_span = 1;
                    t->custom_width.reset(); t->custom_height.reset();
                    config_store_.save_async(cfg_);
                    overlay_->sync_notes_editors();
                    sync_all_windows(true);
                },
                .on_focus_window = [this, tid] { dock_->bring_to_front(tid); },
                .on_rebind_window = [this, tid] { open_rebind_picker(tid); },
                .on_spans_changed = [this] {
                    config_store_.save_async(cfg_);
                    overlay_->sync_notes_editors();
                    sync_all_windows(true);
                },
                .on_closed = [this] { raise_top_chrome(); },
                .get_snapshot = [this, tid] {
                    auto s = build_tile_snapshot_by_id(tid);
                    return s.value_or(OvergridTileSnapshot{});
                }
            });
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_close_click = [this](const std::string& tid) { remove_tile(tid); },
        .on_resize_start = [this](const std::string& tid, uint32_t edges) { on_resize_start(tid, edges); },
        .on_resize_delta = [this](const std::string& tid, uint32_t edges, int dx, int dy) { on_resize_delta(tid, edges, dx, dy); },
        .on_resize_end = [this] { on_resize_end(); }
    });

    dock_bar_ = std::make_unique<DockBarWindow>(gpu_, cfg_, monitors_, theme_, *plugins_, DockBarWindow::Callbacks{
        .on_add_tile = [this] { open_picker_for_free(); },
        .on_toggle_autohide = [this] {
            cfg_.dock_bar_auto_hide = !cfg_.dock_bar_auto_hide;
            config_store_.save_async(cfg_);
            dock_bar_->on_autohide_toggled();
            if (overlay_) overlay_->invalidate();
            raise_top_chrome();
        },
        .on_hide_overlay = [this] { set_overlay_open(false); },
        .on_exit_app = [this] { PostQuitMessage(0); },
        .on_switch_board = [this](const std::string& bid) { switch_board(bid); },
        .on_new_board = [this] {
            if (board_name_ui_->is_open() && board_name_ui_->current_title() == "Новая чистая доска") {
                board_name_ui_->close_dialog(true, false);
                update_animation_timer_state();
                return;
            }
            board_name_ui_->open(monitors_.get(cfg_.monitor_index), "Новая чистая доска",
                                 "Доска " + std::to_string(cfg_.boards.size() + 1),
                                 [this](std::optional<std::string> name) {
                if (!name || name->empty()) {
                    raise_top_chrome();
                    return;
                }
                BoardConfig b;
                b.name = *name;
                b.ensure_valid();
                std::string bid = b.id;
                cfg_.boards.push_back(std::move(b));
                switch_board(bid);
            });
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_rename_board = [this] {
            if (board_name_ui_->is_open() && board_name_ui_->current_title() == "Переименовать доску") {
                board_name_ui_->close_dialog(true, false);
                update_animation_timer_state();
                return;
            }
            board_name_ui_->open(monitors_.get(cfg_.monitor_index), "Переименовать доску",
                                 cfg_.active_board().name,
                                 [this](std::optional<std::string> name) {
                if (!name || name->empty()) {
                    raise_top_chrome();
                    return;
                }
                cfg_.active_board().name = *name;
                config_store_.save_async(cfg_);
                dock_bar_->invalidate();
                raise_top_chrome();
            });
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_duplicate_board = [this] {
            auto copy = cfg_.active_board().clone_as_new(cfg_.active_board().name + " (копия)");
            std::string bid = copy.id;
            cfg_.boards.push_back(std::move(copy));
            switch_board(bid);
        },
        .on_delete_board = [this] {
            if (cfg_.boards.size() <= 1) return;
            std::string del_id = cfg_.active_board_id;
            for (const auto& b : cfg_.boards) {
                if (b.id == del_id) {
                    for (const auto& t : b.tiles) {
                        if (t.kind == TileKind::PluginWidget && plugins_) {
                            plugins_->notify_tile_destroyed(t.plugin_widget_type_id, t.id);
                            last_tile_vis_.erase(t.id);
                        }
                    }
                    break;
                }
            }
            if (fullscreen_tile_id_) fullscreen_tile_id_.reset();
            dock_->undock_board(del_id);
            std::erase_if(cfg_.boards, [&](const BoardConfig& b) { return b.id == del_id; });
            cfg_.active_board_id = cfg_.boards.front().id;
            switch_board(cfg_.active_board_id);
        },
        .on_toggle_board_mode = [this] {
            auto& b = cfg_.active_board();
            bool to_board = !b.is_board_mode;
            if (to_board) {
                auto ws = overlay_->workspace_rect_dip();
                auto geom = overlay_->current_grid_geometry();
                for (auto& t : b.tiles) {
                    if (!t.is_free_positioned) {
                        RectF r = grid_layout::compute_tile_rect(b, geom, t, ws);
                        t.is_free_positioned = true;
                        t.free_x = std::round(r.x - ws.x);
                        t.free_y = std::round(r.y - ws.y);
                        t.custom_width = std::round(r.w);
                        t.custom_height = std::round(r.h);
                    }
                }
            }
            b.is_board_mode = to_board;
            config_store_.save_async(cfg_);
            overlay_->sync_notes_editors();
            sync_all_windows(true);
            dock_bar_->invalidate();
        },
        .on_apply_grid_size = [this](int cols, int rows) {
            cfg_.active_board().resize_grid(cols, rows, [this](const TileItem& rem) {
                dock_->undock_window(rem.id);
                widgets_->remove_tile(rem.id);
                if (fullscreen_tile_id_ && *fullscreen_tile_id_ == rem.id) fullscreen_tile_id_.reset();
                if (rem.kind == TileKind::PluginWidget && plugins_) {
                    plugins_->notify_tile_destroyed(rem.plugin_widget_type_id, rem.id);
                    last_tile_vis_.erase(rem.id);
                }
            });
            config_store_.save_async(cfg_);
            overlay_->sync_notes_editors();
            sync_all_windows(true);
            dock_bar_->invalidate();
        },
        .on_reset_grid_weights = [this] { reset_grid_weights(); },
        .on_toggle_anchor_default = [this] {
            auto& b = cfg_.active_board();
            b.anchor_to_screen_by_default = !b.anchor_to_screen_by_default;
            config_store_.save_async(cfg_);
            show_notification("Энкоринг доски",
                              b.anchor_to_screen_by_default ? "Включён: окна удерживаются в экране" : "Выключен: свободный вынос за края", "⚓");
            dock_bar_->invalidate();
        },
        .on_bring_all_in_screen = [this] { bring_all_tiles_in_screen(); },
        .on_global_opacity_changed = [this](int op) {
            cfg_.hidden_opacity = std::clamp(op, 0, 100);
            config_store_.save_async(cfg_);
            sync_plugin_tile_visibility();
            dock_bar_->invalidate();
        },
        .on_tile_visibility_changed = [this](const std::string& tid, bool vis, std::optional<int> op) {
            if (auto* t = cfg_.active_board().find_tile(tid)) {
                t->visible_when_hidden = vis;
                t->hidden_opacity_override = op;
                config_store_.save_async(cfg_);
                sync_plugin_tile_visibility();
                dock_bar_->invalidate();
            }
        },
        .on_monitor_changed = [this](int idx) {
            cfg_.monitor_index = idx;
            config_store_.save_async(cfg_);
            apply_monitor_bounds();
            sync_all_windows(true);
        },
        .on_dock_edge_changed = [this](DockEdge e) {
            cfg_.dock_bar_edge = e;
            config_store_.save_async(cfg_);
            dock_bar_->update_placement(is_open_);
            raise_top_chrome();
        },
        .on_toggle_dots = [this](bool dots) {
            cfg_.show_backdrop_dots = dots;
            config_store_.save_async(cfg_);
            overlay_->invalidate();
        },
        .on_toggle_sync_window_drag = [this](bool sync_drag) {
            cfg_.sync_window_during_drag = sync_drag;
            config_store_.save_async(cfg_);
            dock_bar_->invalidate();
            show_notification("Режим переноса ячейки",
                              sync_drag ? "Сразу за курсором (без ghost)"
                                        : "Ghost — предпросмотр контура до отпускания", "✥");
        },
        .on_toggle_auto_update = [this](bool enabled) {
            cfg_.auto_update = enabled;
            config_store_.save_async(cfg_);
            dock_bar_->invalidate();
            show_notification("Автообновление",
                              enabled ? "Включено: проверка новых версий на GitHub при запуске"
                                      : "Выключено: обновления проверяются только вручную", "↻");
        },
        .on_check_updates_now = [this] {
            trigger_update_check(true);
        },
        .on_tile_controls_mode_changed = [this](TileControlsDisplayMode mode) {
            cfg_.tile_controls_mode = mode;
            config_store_.save_async(cfg_);
            if (chrome_) chrome_->set_controls_mode(mode);
            if (dock_bar_) dock_bar_->invalidate();
            update_animation_timer_state();
            const char* desc = "Alt — только для ячейки под курсором";
            if (mode == TileControlsDisplayMode::AltAll) desc = "Alt — для всех ячеек сразу";
            else if (mode == TileControlsDisplayMode::Always) desc = "Кнопки настроек и закрытия видны всегда";
            show_notification("Кнопки ячейки", desc, "⚙");
        },
        .on_notification_mode_changed = [this](NotificationDisplayMode mode) {
            cfg_.notification_mode = mode;
            config_store_.save_async(cfg_);
            show_notification("Режим оповещений",
                              mode == NotificationDisplayMode::Always ? "Оповещения отображаются всегда" : "Только при открытом оверлее", "🔔");
        },
        .on_open_plugin_manager = [this] {
            dock_bar_->close_drawer();
            open_plugin_manager(PluginManagerPopup::Tab::Installed);
        },
        .on_open_plugin_catalog = [this] {
            dock_bar_->close_drawer();
            open_plugin_manager(PluginManagerPopup::Tab::Catalog);
        },
        .on_reset_all_plugins = [this] {
            plugins_->reset_all(false);
            show_notification("Плагины сброшены", "Все плагины отключены, восстановлен стандартный вид", "🧩");
        },
        .on_hotkey_recorded = [this](HotkeyRecordTarget target, uint32_t mods, uint32_t vk, const std::string& disp) {
            if (target == HotkeyRecordTarget::ToggleOverlay) {
                cfg_.hotkey_modifiers = mods;
                cfg_.hotkey_vk = vk;
                cfg_.hotkey_display = disp;
                register_hotkeys();
            } else if (target == HotkeyRecordTarget::CaptureWindow) {
                cfg_.capture_hotkey_modifiers = mods;
                cfg_.capture_hotkey_vk = vk;
                cfg_.capture_hotkey_display = disp;
                register_hotkeys();
            } else if (target == HotkeyRecordTarget::DragModifier) {
                cfg_.drag_hotkey_vk = vk;
                cfg_.drag_hotkey_display = disp;
                if (input_hook_) input_hook_->set_hotkeys(cfg_.drag_hotkey_vk, cfg_.controls_hotkey_vk);
            } else if (target == HotkeyRecordTarget::ControlsModifier) {
                cfg_.controls_hotkey_vk = vk;
                cfg_.controls_hotkey_display = disp;
                if (input_hook_) input_hook_->set_hotkeys(cfg_.drag_hotkey_vk, cfg_.controls_hotkey_vk);
            }
            config_store_.save_async(cfg_);
            if (vk == 0) {
                show_notification("Горячая клавиша отключена", "Сочетание удалено", "⌨");
            } else {
                show_notification("Горячая клавиша обновлена", disp, "⌨");
            }
        },
        .on_visibility_changed = [this](bool visible) {
            if (hooks_.has_subscribers(OVERGRID_HOOK_DOCKBAR_VISIBILITY)) {
                OvergridDockBarVisCtx ctx{ visible ? 1 : 0, static_cast<OvergridDockEdge>(cfg_.dock_bar_edge), 0 };
                hooks_.invoke(OVERGRID_HOOK_DOCKBAR_VISIBILITY, &ctx);
            }
            if (overlay_) overlay_->invalidate();
            raise_top_chrome();
        },
        .on_anim_needed = [this] {
            update_animation_timer_state();
        }
    });

    toast_ = std::make_unique<ToastWindow>(gpu_, theme_);
    bubble_ = std::make_unique<TileBubblePopup>(gpu_, theme_, *plugins_);
    picker_ = std::make_unique<TilePickerPopup>(gpu_, theme_, *plugins_);
    plugin_mgr_ui_ = std::make_unique<PluginManagerPopup>(gpu_, theme_, cfg_, *plugins_, *plugin_store_);
    board_name_ui_ = std::make_unique<BoardNamePopup>(gpu_, theme_);
    context_menu_ = std::make_unique<ContextMenuPopup>(gpu_, theme_);

    if (!overlay_->create(hinst_) || !chrome_->create(hinst_) || !dock_bar_->create(hinst_) ||
        !toast_->create(hinst_) || !bubble_->create(hinst_) || !picker_->create(hinst_) ||
        !plugin_mgr_ui_->create(hinst_) || !board_name_ui_->create(hinst_) || !context_menu_->create(hinst_)) {
        return false;
    }

    create_popup_owner_window();

    chrome_->set_controls_mode(cfg_.tile_controls_mode);
    input_hook_->set_hotkeys(cfg_.drag_hotkey_vk, cfg_.controls_hotkey_vk);

    audio_.initialize(overlay_->hwnd(), OverlayWindow::kMsgAudioChanged);
    setup_tray_icon();
    register_hotkeys();

    // Check if the previous run crashed and automatically disable the offending plugin BEFORE loading plugins!
    auto prev_crash = crash_guard::inspect_previous_session_and_start();
    disabled_crashed_plugin_ = false;
    crashed_plugin_id_.clear();
    crashed_plugin_reason_.clear();
    if (prev_crash.detected && prev_crash.caused_by_plugin && !prev_crash.plugin_id.empty()) {
        std::erase(cfg_.plugins.enabled_ids, prev_crash.plugin_id);
        disabled_crashed_plugin_ = true;
        crashed_plugin_id_ = prev_crash.plugin_id;
        crashed_plugin_reason_ = prev_crash.reason.empty()
            ? "Вызвал критический вылет в предыдущем сеансе"
            : ("Отключён после прошлого вылета: " + prev_crash.reason);
        config_store_.save_now(cfg_);
    }

    // Open and render the overlay IMMEDIATELY before loading plugins so startup is always
    // instant and 100% offline-capable even if an installed plugin performs slow/network init.
    apply_monitor_bounds();
    remember_external_foreground(GetForegroundWindow());
    set_overlay_open(true, true);
    render_dirty_windows();

    if (disabled_crashed_plugin_) {
        std::string pname = prev_crash.plugin_name.empty() ? prev_crash.plugin_id : prev_crash.plugin_name;
        std::string msg = "Плагин «" + pname + "» вызвал прошлый вылет и был отключён";
        if (!prev_crash.reason.empty()) msg += " (" + prev_crash.reason + ")";
        show_notification("Плагин отключён после сбоя", msg, "🛡");
    } else if (prev_crash.detected) {
        std::string msg = "Предыдущий сеанс завершился аварийно (плагины не причастны)";
        if (!prev_crash.reason.empty()) msg += ": " + prev_crash.reason;
        show_notification("Восстановление после сбоя", msg, "ℹ");
    } else if (!updated_from_version_.empty()) {
        show_notification("Overgrid обновлён до v" + std::string(kAppVersion),
                          "Автоматическое обновление с v" + updated_from_version_ + " завершено", "✦");
    } else {
        std::string hk_info = cfg_.hotkey_display.empty()
            ? "Горячая клавиша оверлея отключена"
            : ("Клавиша: " + cfg_.hotkey_display);
        show_notification("Overgrid v" + std::string(kAppVersion) + " Native готов",
                          "DirectComposition GPU • " + hk_info, "✦");
    }

    updater_ = std::make_unique<AutoUpdater>([this](const UpdateEvent& ev) {
        {
            std::lock_guard lock(update_ev_mu_);
            pending_update_events_.push_back(ev);
        }
        if (overlay_ && overlay_->hwnd()) {
            PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgUpdateEvent, 0, 0);
        }
    });

    if (overlay_ && overlay_->hwnd()) {
        PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgDeferredStartup, 0, 0);
        if (cfg_.auto_update) {
            SetTimer(overlay_->hwnd(), kAutoUpdateTimerId, 1500, nullptr);
        }
    }

    return true;
}

void AppController::complete_deferred_startup() {
    if (deferred_startup_done_ || shutting_down_) return;
    deferred_startup_done_ = true;

    plugins_->discover_and_restore(cfg_.plugins.enabled_ids, cfg_.plugins.priority_order);

    if (disabled_crashed_plugin_ && !crashed_plugin_id_.empty()) {
        plugins_->mark_plugin_faulted(crashed_plugin_id_, crashed_plugin_reason_);
    }

    if (dock_bar_) dock_bar_->update_placement(is_open_);
    sync_all_windows(true);
    render_dirty_windows();
    update_animation_timer_state();

    if (overlay_ && overlay_->hwnd() && cfg_.plugins.auto_update_plugins) {
        SetTimer(overlay_->hwnd(), kPluginAutoUpdateTimerId, 4000, nullptr);
    }

    if (!startup_uri_.empty()) {
        std::string uri = std::move(startup_uri_);
        startup_uri_.clear();
        handle_overgrid_uri(uri);
    }
}

void AppController::setup_tray_icon() {
    tray_nid_.cbSize = sizeof(tray_nid_);
    tray_nid_.hWnd = overlay_->hwnd();
    tray_nid_.uID = 1;
    tray_nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray_nid_.uCallbackMessage = OverlayWindow::kMsgTray;
    tray_nid_.hIcon = LoadIconW(hinst_, MAKEINTRESOURCEW(101));
    if (!tray_nid_.hIcon) tray_nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    std::wstring tip = L"Overgrid v" + utf8_to_wide(kAppVersion) + L" Native";
    wcsncpy_s(tray_nid_.szTip, tip.c_str(), _TRUNCATE);
    tray_installed_ = Shell_NotifyIconW(NIM_ADD, &tray_nid_) != FALSE;
}

void AppController::remove_tray_icon() {
    if (tray_installed_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_nid_);
        tray_installed_ = false;
    }
}

void AppController::show_tray_menu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CMD_TOGGLE, L"Открыть / Скрыть оверлей");
    AppendMenuW(menu, MF_STRING, CMD_PLUGINS, L"Менеджер плагинов...");
    AppendMenuW(menu, MF_STRING, CMD_BRING_IN, L"Вернуть окна в границы экрана");
    AppendMenuW(menu, MF_STRING, CMD_RESET_GRID, L"Сбросить пропорции сетки");
    AppendMenuW(menu, MF_STRING, CMD_CHECK_UPDATE, L"Проверить обновления");

    const auto& pitems = plugins_->tray_items();
    if (!pitems.empty()) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < pitems.size(); ++i) {
            AppendMenuW(menu, MF_STRING, CMD_PLUGIN_BASE + static_cast<UINT>(i), utf8_to_wide(pitems[i].text).c_str());
        }
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"Выход");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(overlay_->hwnd());
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, overlay_->hwnd(), nullptr);
    PostMessageW(overlay_->hwnd(), WM_NULL, 0, 0);
    DestroyMenu(menu);
    raise_top_chrome();

    if (cmd == CMD_TOGGLE) toggle_overlay();
    else if (cmd == CMD_PLUGINS) {
        if (!is_open_) set_overlay_open(true);
        open_plugin_manager(PluginManagerPopup::Tab::Installed);
    } else if (cmd == CMD_BRING_IN) bring_all_tiles_in_screen();
    else if (cmd == CMD_RESET_GRID) reset_grid_weights();
    else if (cmd == CMD_CHECK_UPDATE) trigger_update_check(true);
    else if (cmd == CMD_EXIT) PostQuitMessage(0);
    else if (cmd >= CMD_PLUGIN_BASE) {
        size_t idx = cmd - CMD_PLUGIN_BASE;
        if (idx < pitems.size() && pitems[idx].on_click) {
            std::string pid = pitems[idx].plugin_id;
            auto fn = pitems[idx].on_click;
            auto ud = pitems[idx].user_data;
            DWORD exc_code = 0;
            bool ok = true;
            {
                crash_guard::PluginCallScope scope(pid.c_str());
                ok = call_tray_plugin_seh(fn, ud, &exc_code);
            }
            if (!ok) {
                char buf[96]{};
                std::snprintf(buf, sizeof(buf), "Сбой в пункте меню трея (0x%08lX)", static_cast<unsigned long>(exc_code));
                plugins_->report_runtime_fault(pid, buf);
            }
        }
    }
}

void AppController::register_hotkeys() {
    if (!overlay_ || !overlay_->hwnd()) return;
    unregister_hotkeys();
    bool ok1 = (cfg_.hotkey_vk == 0) ||
        (RegisterHotKey(overlay_->hwnd(), kHotkeyToggle, cfg_.hotkey_modifiers | MOD_NOREPEAT, cfg_.hotkey_vk) != FALSE);
    bool ok2 = (cfg_.capture_hotkey_vk == 0) ||
        (RegisterHotKey(overlay_->hwnd(), kHotkeyCapture, cfg_.capture_hotkey_modifiers | MOD_NOREPEAT, cfg_.capture_hotkey_vk) != FALSE);
    if (!ok1 || !ok2) {
        dock_bar_->set_status_hint("Одна из горячих клавиш занята другой программой");
    } else {
        dock_bar_->set_status_hint("");
    }
}

void AppController::unregister_hotkeys() {
    if (!overlay_ || !overlay_->hwnd()) return;
    UnregisterHotKey(overlay_->hwnd(), kHotkeyToggle);
    UnregisterHotKey(overlay_->hwnd(), kHotkeyCapture);
}

bool AppController::register_plugin_hotkey(const std::string& plugin_id, const OvergridHotkeyDescV4& desc) {
    if (!overlay_ || !overlay_->hwnd() || !desc.id || !desc.on_trigger || desc.default_vk == 0) return false;

    uint32_t win_mods = MOD_NOREPEAT;
    if (desc.default_modifiers & OVERGRID_MOD_SHIFT) win_mods |= MOD_SHIFT;
    if (desc.default_modifiers & OVERGRID_MOD_CTRL)  win_mods |= MOD_CONTROL;
    if (desc.default_modifiers & OVERGRID_MOD_ALT)   win_mods |= MOD_ALT;
    if (desc.default_modifiers & OVERGRID_MOD_WIN)   win_mods |= MOD_WIN;

    // Reject duplicate registration of the same plugin hotkey ID
    for (const auto& existing : plugin_hotkeys_) {
        if (existing.plugin_id == plugin_id && existing.id == desc.id) return false;
    }

    int win_id = next_plugin_hotkey_id_++;
    if (!RegisterHotKey(overlay_->hwnd(), win_id, win_mods, desc.default_vk)) {
        OutputDebugStringW(utf8_to_wide(
            "[Overgrid Plugin WARN " + plugin_id + "] Не удалось зарегистрировать горячую клавишу '" +
            std::string(desc.id) + "' (конфликт комбинации)\n").c_str());
        return false;
    }

    plugin_hotkeys_.push_back(PluginHotkeyEntry{
        win_id,
        plugin_id,
        desc.id,
        desc.label_utf8 ? desc.label_utf8 : desc.id,
        win_mods,
        desc.default_vk,
        desc.on_trigger,
        desc.user_data
    });
    return true;
}

void AppController::unregister_plugin_hotkeys(const std::string& plugin_id) {
    HWND h = (overlay_ && overlay_->hwnd()) ? overlay_->hwnd() : nullptr;
    for (auto it = plugin_hotkeys_.begin(); it != plugin_hotkeys_.end(); ) {
        if (it->plugin_id == plugin_id) {
            if (h) UnregisterHotKey(h, it->win_id);
            it = plugin_hotkeys_.erase(it);
        } else {
            ++it;
        }
    }
}

void AppController::unregister_all_plugin_hotkeys() {
    HWND h = (overlay_ && overlay_->hwnd()) ? overlay_->hwnd() : nullptr;
    if (h) {
        for (const auto& hk : plugin_hotkeys_) {
            UnregisterHotKey(h, hk.win_id);
        }
    }
    plugin_hotkeys_.clear();
}

TileItem* AppController::find_tile_any_board(const std::string& tile_id, BoardConfig** out_board) {
    if (auto* t = cfg_.active_board().find_tile(tile_id)) {
        if (out_board) *out_board = &cfg_.active_board();
        return t;
    }
    for (auto& b : cfg_.boards) {
        if (auto* t = b.find_tile(tile_id)) {
            if (out_board) *out_board = &b;
            return t;
        }
    }
    return nullptr;
}

const TileItem* AppController::find_tile_any_board(const std::string& tile_id, const BoardConfig** out_board) const {
    if (const auto* t = cfg_.active_board().find_tile(tile_id)) {
        if (out_board) *out_board = &cfg_.active_board();
        return t;
    }
    for (const auto& b : cfg_.boards) {
        if (const auto* t = b.find_tile(tile_id)) {
            if (out_board) *out_board = &b;
            return t;
        }
    }
    return nullptr;
}

void AppController::clear_widget_focus() {
    for (auto& [_, w] : widget_windows_) {
        if (w && w->has_plugin_focus()) {
            w->set_plugin_focus(false);
        }
    }
}

void AppController::set_tile_fullscreen(const std::string& tile_id, bool fullscreen) {
    if (fullscreen) {
        const auto* t = cfg_.active_board().find_tile(tile_id);
        if (!t || t->kind == TileKind::Window) return;
        if (fullscreen_tile_id_ && *fullscreen_tile_id_ == tile_id) return;
        fullscreen_tile_id_ = tile_id;
        if (bubble_) bubble_->close_bubble(true);
        if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
    } else {
        if (!fullscreen_tile_id_ || *fullscreen_tile_id_ != tile_id) return;
        fullscreen_tile_id_.reset();
    }
    sync_all_windows(true);
    render_dirty_windows();
}

void AppController::notify_plugin_tiles_on_enable(const std::string& plugin_id) {
    if (!plugins_) return;
    std::string prefix = plugin_id + ":";
    // Ensure active board widget windows exist before notifying created so attach_tile_surface works immediately!
    sync_widget_windows(false);

    struct PendingTile {
        std::string widget_type_id;
        std::string tile_id;
    };
    std::vector<PendingTile> matching;
    for (const auto& b : cfg_.boards) {
        for (const auto& t : b.tiles) {
            if (t.kind == TileKind::PluginWidget && t.plugin_widget_type_id.rfind(prefix, 0) == 0) {
                matching.push_back({ t.plugin_widget_type_id, t.id });
            }
        }
    }

    for (const auto& m : matching) {
        if (const auto* t = find_tile_any_board(m.tile_id)) {
            OvergridTileSnapshot snap = build_tile_snapshot(*t);
            plugins_->notify_tile_created(m.widget_type_id, m.tile_id, snap);
        }
    }
    sync_plugin_tile_visibility();
}

void AppController::cleanup_plugin_runtime_resources(const std::string& plugin_id) {
    std::string prefix = plugin_id + ":";

    // 1. Detach all embedded GPU/HWND surfaces owned by this plugin across all widget tiles
    for (auto& [tid, w] : widget_windows_) {
        if (!w) continue;
        w->detach_surfaces_for_plugin(plugin_id);
        if (const auto* t = cfg_.active_board().find_tile(tid);
            t && t->kind == TileKind::PluginWidget && t->plugin_widget_type_id.rfind(prefix, 0) == 0) {
            w->cancel_pointer_capture();
            if (w->has_plugin_focus()) w->set_plugin_focus(false);
            w->clear_plugin_cache();
        }
    }
    std::erase_if(surface_to_tile_, [this](const auto& kv) {
        auto wit = widget_windows_.find(kv.second);
        return wit == widget_windows_.end() || !wit->second || !wit->second->has_surface(kv.first);
    });

    // 2. Exit fullscreen if a tile belonging to this plugin was fullscreen
    if (fullscreen_tile_id_) {
        if (const auto* t = find_tile_any_board(*fullscreen_tile_id_);
            t && t->kind == TileKind::PluginWidget && t->plugin_widget_type_id.rfind(prefix, 0) == 0) {
            fullscreen_tile_id_.reset();
            sync_all_windows(true);
        }
    }

    // 3. Close context menu and dock tab if owned by this plugin
    if (context_menu_) context_menu_->close_for_plugin(plugin_id);
    if (dock_bar_) {
        dock_bar_->close_plugin_tab_if_owned_by(plugin_id);
        dock_bar_->clear_plugin_cache();
    }

    // 4. Unregister all global hotkeys and popup windows registered by this plugin
    unregister_plugin_hotkeys(plugin_id);
    {
        std::lock_guard lock(plugin_popups_mu_);
        std::erase_if(plugin_popups_, [&](const PluginPopupEntry& e) {
            return e.plugin_id == plugin_id;
        });
    }

    // 5. Clear visibility cache for this plugin's tiles so re-enabling delivers fresh initial states
    for (const auto& b : cfg_.boards) {
        for (const auto& t : b.tiles) {
            if (t.kind == TileKind::PluginWidget && t.plugin_widget_type_id.rfind(prefix, 0) == 0) {
                last_tile_vis_.erase(t.id);
            }
        }
    }
}

void AppController::sync_plugin_tile_visibility() {
    if (!plugins_ || shutting_down_) return;

    struct VisChange {
        std::string widget_type_id;
        std::string tile_id;
        TileVisCache state;
    };
    std::vector<VisChange> changes;

    const std::string& active_bid = cfg_.active_board().id;
    for (const auto& b : cfg_.boards) {
        bool is_active_board = (b.id == active_bid);
        for (const auto& t : b.tiles) {
            if (t.kind != TileKind::PluginWidget) continue;
            const auto* pw = plugins_->find_widget(t.plugin_widget_type_id);
            if (!pw || !pw->on_tile_visibility_changed) continue;

            TileVisCache cur{};
            if (!is_active_board) {
                cur = { OVERGRID_VIS_PARKED_BOARD, 0, 1 };
            } else if (is_open_) {
                cur = { OVERGRID_VIS_OPEN, 100, 0 };
            } else {
                int eff = t.effective_hidden_opacity(cfg_.hidden_opacity);
                if (eff > 0) cur = { OVERGRID_VIS_HUD, eff, 1 };
                else cur = { OVERGRID_VIS_HIDDEN, 0, 1 };
            }

            auto it = last_tile_vis_.find(t.id);
            if (it == last_tile_vis_.end() || it->second != cur) {
                last_tile_vis_[t.id] = cur;
                changes.push_back({ t.plugin_widget_type_id, t.id, cur });
            }
        }
    }

    for (const auto& c : changes) {
        plugins_->notify_tile_visibility_changed(c.widget_type_id, c.tile_id,
                                                 c.state.vis, c.state.hud_opacity, c.state.is_click_through);
    }
}

bool AppController::is_valid_external_window(HWND hwnd, bool require_app_window) const {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
    if (hwnd == GetShellWindow()) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    if (dock_ && dock_->is_hwnd_docked(hwnd)) return false;
    if (is_registered_plugin_popup(hwnd)) return false;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_NOACTIVATE) != 0) return false;
    if ((ex & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) return false;
    if (require_app_window && (ex & WS_EX_TOOLWINDOW) != 0 && (ex & WS_EX_APPWINDOW) == 0) {
        return false;
    }

    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, 128) > 0) {
        static const wchar_t* const kIgnoredClasses[] = {
            L"Progman",
            L"WorkerW",
            L"Shell_TrayWnd",
            L"Shell_SecondaryTrayWnd",
            L"NotifyIconOverflowWindow",
            L"TopLevelWindowForOverflowXamlIsland",
            L"XamlExplorerHostIslandWindow",
            L"TaskListThumbnailWnd",
            L"Windows.UI.Core.CoreWindow",
            L"MultitaskingViewFrame",
            L"#32768"
        };
        for (const wchar_t* c : kIgnoredClasses) {
            if (_wcsicmp(cls, c) == 0) return false;
        }
    }

    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    if (require_app_window) {
        if (!IsWindowEnabled(hwnd)) return false;
        RECT rc{};
        if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 64 || (rc.bottom - rc.top) < 48) {
            return false;
        }
    }
    return true;
}

void AppController::remember_external_foreground(HWND hwnd) {
    if (!is_valid_external_window(hwnd)) return;
    last_external_fg_hwnd_ = hwnd;
    HWND owner = GetAncestor(hwnd, GA_ROOTOWNER);
    last_external_fg_owner_ = (owner && owner != hwnd && is_valid_external_window(owner)) ? owner : nullptr;
}

HWND AppController::find_fallback_external_window() const {
    for (HWND h = GetTopWindow(nullptr); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
        if (is_valid_external_window(h, true)) {
            return h;
        }
    }
    return nullptr;
}

HWND AppController::resolve_restore_foreground_target() const {
    HWND cur_fg = GetForegroundWindow();
    if (is_valid_external_window(cur_fg)) {
        return cur_fg;
    }

    auto resolve_candidate = [this](HWND cand) -> HWND {
        if (!cand || !IsWindow(cand)) return nullptr;
        HWND popup = GetLastActivePopup(cand);
        if (popup && popup != cand && is_valid_external_window(popup)) {
            return popup;
        }
        return is_valid_external_window(cand) ? cand : nullptr;
    };

    if (HWND h = resolve_candidate(last_external_fg_hwnd_)) return h;
    if (HWND h = resolve_candidate(last_external_fg_owner_)) return h;
    return find_fallback_external_window();
}

void AppController::restore_foreground_window(HWND target) {
    if (!target || !IsWindow(target)) return;

    auto is_same_window_tree = [](HWND a, HWND b) -> bool {
        if (!a || !b) return false;
        if (a == b) return true;
        HWND ra = GetAncestor(a, GA_ROOTOWNER);
        HWND rb = GetAncestor(b, GA_ROOTOWNER);
        return ra && ra == rb;
    };

    if (is_same_window_tree(GetForegroundWindow(), target)) return;

    // Attempt 1: Direct transfer (succeeds when Overgrid is foreground or handling WM_HOTKEY)
    if (SetForegroundWindow(target) && is_same_window_tree(GetForegroundWindow(), target)) {
        return;
    }

    // Attempt 2: Briefly attach thread input queues when a docked window in another process
    // currently holds foreground and Windows' foreground lock rejected Attempt 1.
    HWND cur_fg = GetForegroundWindow();
    DWORD cur_tid = GetCurrentThreadId();
    DWORD fg_tid = (cur_fg && IsWindow(cur_fg) && !IsHungAppWindow(cur_fg))
        ? GetWindowThreadProcessId(cur_fg, nullptr)
        : 0;
    DWORD target_tid = !IsHungAppWindow(target)
        ? GetWindowThreadProcessId(target, nullptr)
        : 0;

    bool attached_fg = false;
    bool attached_target = false;
    if (fg_tid != 0 && fg_tid != cur_tid) {
        attached_fg = AttachThreadInput(cur_tid, fg_tid, TRUE) != FALSE;
    }
    if (target_tid != 0 && target_tid != cur_tid && target_tid != fg_tid) {
        attached_target = AttachThreadInput(cur_tid, target_tid, TRUE) != FALSE;
    }

    BringWindowToTop(target);
    SetForegroundWindow(target);

    if (attached_target) AttachThreadInput(cur_tid, target_tid, FALSE);
    if (attached_fg) AttachThreadInput(cur_tid, fg_tid, FALSE);
}

void AppController::set_overlay_open(bool open, bool immediate) {
    if (hooks_.has_subscribers(OVERGRID_HOOK_OVERLAY_TOGGLING)) {
        OvergridOverlayToggleCtx ctx{ open ? 1 : 0, cfg_.hidden_opacity, 0 };
        hooks_.invoke(OVERGRID_HOOK_OVERLAY_TOGGLING, &ctx);
        if (ctx.cancel) return;
        cfg_.hidden_opacity = std::clamp(ctx.hidden_opacity, 0, 100);
    }

    bool was_open = is_open_;
    if (open && !was_open) {
        remember_external_foreground(GetForegroundWindow());
    }

    HWND restore_target = nullptr;
    if (!open && was_open) {
        restore_target = resolve_restore_foreground_target();
        if (!restore_target) {
            HWND cur_fg = GetForegroundWindow();
            DWORD fg_pid = 0;
            if (cur_fg) GetWindowThreadProcessId(cur_fg, &fg_pid);
            bool fg_is_overlay_or_docked = cur_fg && (fg_pid == GetCurrentProcessId() || (dock_ && dock_->is_hwnd_docked(cur_fg)));
            if (fg_is_overlay_or_docked) {
                restore_target = GetShellWindow();
            }
        }
    }

    is_open_ = open;
    input_hook_->set_active(open);
    if (!open) {
        if (restore_target) {
            // Transfer foreground BEFORE hiding Overgrid's own windows so Windows grants
            // foreground activation cleanly while Overgrid is still the foreground process.
            restore_foreground_window(restore_target);
        }
        if (context_menu_) context_menu_->close_menu(true);
        if (bubble_) bubble_->close_bubble(true);
        if (picker_) picker_->close_picker(true, true);
        if (plugin_mgr_ui_) plugin_mgr_ui_->close_dialog(true);
        if (board_name_ui_) board_name_ui_->close_dialog(true, true);
        clear_widget_focus();
    }

    overlay_->set_overlay_open(open, immediate);
    dock_bar_->update_placement(open);
    if (open) chrome_->show(false);
    else chrome_->hide();

    sync_all_windows(true);
    sync_plugin_tile_visibility();
    update_animation_timer_state();

    if (!open && was_open && restore_target) {
        HWND cur_fg = GetForegroundWindow();
        if (cur_fg != restore_target && !is_valid_external_window(cur_fg)) {
            restore_foreground_window(restore_target);
        }
    }
}

void AppController::toggle_overlay() {
    set_overlay_open(!is_open_);
}

void AppController::capture_focused_window() {
    if (shutting_down_) return;
    HWND fg = GetForegroundWindow();
    if (fg) {
        if (HWND root = GetAncestor(fg, GA_ROOT)) fg = root;
    }
    auto docked_set = dock_->get_docked_handles();
    if (!fg || !IsWindow(fg)) {
        show_notification("Нет активного окна", "Сфокусируйтесь на окне приложения", "⚠");
        return;
    }
    if (docked_set.contains(fg)) {
        show_notification("Окно уже в оверлее", "Сфокусированное окно уже добавлено на доску", "ℹ");
        return;
    }
    auto info = window_enumerator::try_get_window_info(fg, &docked_set);
    if (!info) {
        show_notification("Не удалось захватить окно", "Сфокусируйтесь на внешнем окне приложения", "⚠");
        return;
    }

    auto& board = cfg_.active_board();
    std::optional<std::pair<int, int>> cell;
    if (!board.is_board_mode) cell = grid_layout::find_first_free_cell(board);

    TilePickerPopup::Result res;
    res.kind = TileKind::Window;
    res.window = *info;
    if (!add_tile_from_picker(res, cell, std::nullopt)) {
        show_notification("Не удалось захватить окно", "Нет прав управления окном (возможно, запущено от администратора)", "⚠");
        return;
    }

    // If captured while overlay is hidden, the captured window is now a click-through
    // WS_EX_NOACTIVATE HUD tile; move focus away from it cleanly so input & hotkeys stay predictable.
    if (!is_open_) {
        if (last_external_fg_hwnd_ == fg || (dock_ && dock_->is_hwnd_docked(last_external_fg_hwnd_))) {
            last_external_fg_hwnd_ = nullptr;
        }
        if (last_external_fg_owner_ == fg || (dock_ && dock_->is_hwnd_docked(last_external_fg_owner_))) {
            last_external_fg_owner_ = nullptr;
        }
        HWND cur_fg = GetForegroundWindow();
        if (cur_fg && (cur_fg == fg || (dock_ && dock_->is_hwnd_docked(cur_fg)))) {
            HWND fallback = find_fallback_external_window();
            restore_foreground_window(fallback ? fallback : GetShellWindow());
        }
    }

    show_notification("Окно добавлено в оверлей", info->title, "⊞");
}

void AppController::show_notification(const std::string& title, const std::string& msg, const std::string& icon) {
    if (shutting_down_ || !toast_) return;
    if (cfg_.notification_mode == NotificationDisplayMode::OverlayOnly && !is_open_) return;
    toast_->position_on_monitor(monitors_.get(cfg_.monitor_index));
    toast_->show_toast(title, msg, icon);
    raise_top_chrome();
    update_animation_timer_state();
}

void AppController::trigger_update_check(bool manual) {
    if (shutting_down_ || !updater_) return;
    if (!updater_->check_async(manual, true)) {
        if (manual) {
            show_notification("Проверка обновлений", "Обновление уже проверяется или загружается...", "↻");
        }
        return;
    }
    if (manual) {
        show_notification("Проверка обновлений", "Проверяем новую версию на GitHub...", "↻");
    }
}

void AppController::process_update_events() {
    if (shutting_down_) return;
    std::vector<UpdateEvent> events;
    {
        std::lock_guard lock(update_ev_mu_);
        events.swap(pending_update_events_);
    }

    for (const auto& ev : events) {
        switch (ev.status) {
            case UpdateStatus::Downloading:
                update_download_notified_ = true;
                show_notification("Найдено обновление " + ev.latest_version,
                                  "Скачиваем новую версию с GitHub...", "↻");
                break;
            case UpdateStatus::ReadyToRestart:
                ready_update_ = ev;
                show_notification("Обновление " + ev.latest_version + " готово",
                                  "Перезапуск Overgrid для установки обновления...", "✦");
                if (overlay_ && overlay_->hwnd()) {
                    SetTimer(overlay_->hwnd(), kUpdateApplyTimerId, 1800, nullptr);
                }
                break;
            case UpdateStatus::UpToDate:
                update_download_notified_ = false;
                if (ev.manual_check) {
                    show_notification("Обновления не требуются",
                                      "Установлена актуальная версия v" + std::string(kAppVersion), "✓");
                }
                break;
            case UpdateStatus::Offline:
                update_download_notified_ = false;
                if (ev.manual_check) {
                    show_notification("Нет доступа к интернету",
                                      "Не удалось подключиться к GitHub для проверки обновлений", "⚠");
                }
                break;
            case UpdateStatus::Failed: {
                bool notify = ev.manual_check || update_download_notified_;
                update_download_notified_ = false;
                if (notify) {
                    show_notification("Ошибка автообновления", ev.error_message, "⚠");
                }
                break;
            }
            default:
                break;
        }
    }
}

void AppController::apply_pending_update_and_restart() {
    if (shutting_down_ || !ready_update_) return;

    // Defer restart briefly if user is actively dragging or resizing a tile
    if (!drag_tile_id_.empty() || !resize_tile_id_.empty()) {
        if (overlay_ && overlay_->hwnd()) {
            SetTimer(overlay_->hwnd(), kUpdateApplyTimerId, 500, nullptr);
        }
        return;
    }

    UpdateEvent upd = std::move(*ready_update_);
    ready_update_.reset();

    std::wstring exe_path;
    std::string err;
    if (!AutoUpdater::apply_staged_update(upd.staged_exe_path, upd.staged_dir, exe_path, err)) {
        AutoUpdater::cleanup_after_update(upd.temp_root_dir);
        show_notification("Не удалось обновить приложение", err, "⚠");
        return;
    }

    update_relaunch_.active = true;
    update_relaunch_.exe_path = std::move(exe_path);
    update_relaunch_.old_version = kAppVersion;
    update_relaunch_.cleanup_dir = std::move(upd.temp_root_dir);

    PostQuitMessage(0);
}

void AppController::open_plugin_manager(PluginManagerPopup::Tab tab, const std::string& initial_search) {
    if (!plugin_mgr_ui_ || shutting_down_) return;
    auto mon = monitors_.get(cfg_.monitor_index);
    PluginManagerPopup::Callbacks cb{
        .notify = [this](const std::string& t, const std::string& m) { show_notification(t, m, "🧩"); },
        .on_closed = [this] { raise_top_chrome(); },
        .on_refresh_catalog = [this](bool manual) {
            if (plugin_store_) {
                plugin_store_->refresh_catalog_async(cfg_.plugins.registry_urls, manual);
                if (plugin_mgr_ui_) plugin_mgr_ui_->invalidate();
            }
        },
        .on_check_updates = [this](bool manual) {
            trigger_plugin_update_check(manual);
        },
        .on_toggle_auto_update = [this](bool enabled) {
            cfg_.plugins.auto_update_plugins = enabled;
            config_store_.save_async(cfg_);
            show_notification("Автообновление плагинов",
                              enabled ? "Включено: фоновая проверка и hot-swap обновление плагинов"
                                      : "Выключено: обновления плагинов проверяются вручную", "🧩");
        },
        .on_install_entry = [this](const PluginCatalogEntry& entry) {
            if (plugin_store_) {
                show_notification("Загрузка плагина", entry.name + " v" + entry.version + "...", "↻");
                plugin_store_->download_entry_async(entry, false);
                if (plugin_mgr_ui_) plugin_mgr_ui_->invalidate();
            }
        },
        .on_prompt_install_source = [this] {
            if (!board_name_ui_) return;
            board_name_ui_->open(monitors_.get(cfg_.monitor_index),
                "Установить плагин (GitHub owner/repo или URL .goplugin)",
                "",
                [this](std::optional<std::string> src) {
                    if (src && !src->empty() && plugin_store_) {
                        show_notification("Поиск и загрузка плагина", *src, "↻");
                        plugin_store_->install_from_source_async(*src, cfg_.plugins.registry_urls);
                    }
                    raise_top_chrome();
                },
                512, 520.0f);
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_prompt_add_registry = [this] {
            if (!board_name_ui_) return;
            board_name_ui_->open(monitors_.get(cfg_.monitor_index),
                "Добавить открытый реестр (URL registry.json)",
                "https://",
                [this](std::optional<std::string> url) {
                    if (url && (url->rfind("https://", 0) == 0 || url->rfind("http://", 0) == 0)) {
                        auto& list = cfg_.plugins.registry_urls;
                        if (std::find(list.begin(), list.end(), *url) == list.end()) {
                            list.push_back(*url);
                            config_store_.save_async(cfg_);
                            show_notification("Реестр добавлен", *url, "🧩");
                            if (plugin_store_) plugin_store_->refresh_catalog_async(list, true);
                        } else {
                            show_notification("Реестр уже подключён", *url, "ℹ");
                        }
                    }
                    raise_top_chrome();
                },
                512, 520.0f);
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_publish_plugin = [this] {
            if (!board_name_ui_) return;
            board_name_ui_->open(monitors_.get(cfg_.monitor_index),
                "Опубликовать в общий каталог (ссылка GitHub с .goplugin в релизе)",
                "https://github.com/",
                [this](std::optional<std::string> url) {
                    if (url && !url->empty() && plugin_store_) {
                        show_notification("Отправка в каталог", "Проверяем релиз " + *url + "...", "↻");
                        plugin_store_->submit_github_plugin_async(*url, cfg_.plugins.registry_urls);
                    }
                    raise_top_chrome();
                },
                512, 540.0f);
            raise_top_chrome();
            update_animation_timer_state();
        },
        .on_open_web_catalog = [this] {
            std::wstring web_url = L"https://men4il.github.io/Overgrid/registry/";
            ShellExecuteW(nullptr, L"open", web_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    plugin_mgr_ui_->open(mon, std::move(cb), tab, initial_search);
    raise_top_chrome();
    update_animation_timer_state();
}

void AppController::trigger_plugin_update_check(bool manual) {
    if (shutting_down_ || !plugin_store_ || !plugins_) return;
    std::vector<InstalledPluginSnapshot> snaps;
    snaps.reserve(plugins_->plugins().size());
    for (const auto& rec : plugins_->plugins()) {
        InstalledPluginSnapshot s;
        s.id = rec.manifest.id;
        s.name = rec.manifest.name;
        s.version = rec.manifest.version;
        s.update_repo = !rec.manifest.update_repo.empty() ? rec.manifest.update_repo : rec.install_meta.update_repo;
        s.asset_pattern = rec.manifest.asset_pattern;
        s.source_registry = rec.install_meta.source_registry;
        s.is_active = (rec.status == PluginStatus::Active);
        snaps.push_back(std::move(s));
    }
    if (manual) {
        show_notification("Проверка плагинов", "Проверяем обновления в открытых реестрах...", "↻");
    }
    bool auto_dl = !manual && cfg_.plugins.auto_update_plugins;
    plugin_store_->check_updates_async(cfg_.plugins.registry_urls, snaps, manual, auto_dl);
}

void AppController::process_plugin_store_events() {
    if (shutting_down_) return;
    std::vector<PluginStoreEvent> events;
    {
        std::lock_guard lock(plugin_store_ev_mu_);
        events.swap(pending_plugin_store_events_);
    }

    namespace fs = std::filesystem;
    bool ui_dirty = false;

    for (const auto& ev : events) {
        switch (ev.kind) {
            case PluginStoreEventKind::CatalogSyncStateChanged:
                ui_dirty = true;
                break;
            case PluginStoreEventKind::CatalogUpdated:
                ui_dirty = true;
                if (plugin_store_ && plugins_) {
                    for (const auto& rid : plugin_store_->revoked_ids_snapshot()) {
                        if (const auto* rec = plugins_->find_plugin(rid); rec && rec->status == PluginStatus::Active) {
                            plugins_->disable_plugin(rid);
                            plugins_->mark_plugin_faulted(rid, "Отключён реестром безопасности (revokedIds)");
                            show_notification("Плагин заблокирован",
                                              "«" + rec->manifest.name + "» отключён по списку безопасности реестра", "🛡");
                        }
                    }
                }
                break;
            case PluginStoreEventKind::CatalogOffline:
                ui_dirty = true;
                if (ev.manual) {
                    show_notification("Каталог плагинов (оффлайн)", ev.message, "ℹ");
                }
                break;
            case PluginStoreEventKind::CatalogError:
                ui_dirty = true;
                if (ev.manual) {
                    show_notification("Ошибка каталога плагинов", ev.message, "⚠");
                }
                break;
            case PluginStoreEventKind::DownloadProgress:
                ui_dirty = true;
                break;
            case PluginStoreEventKind::UpdatesChecked:
                ui_dirty = true;
                if (ev.manual) {
                    show_notification("Обновления плагинов", ev.message, ev.updates_found > 0 ? "✦" : "✓");
                }
                break;
            case PluginStoreEventKind::PluginSubmitted:
                ui_dirty = true;
                show_notification("Плагин отправлен в каталог", ev.message, "✦");
                if (overlay_ && overlay_->hwnd()) {
                    // Auto-refresh catalog after CI finishes validating & pushing registry.json
                    SetTimer(overlay_->hwnd(), kPostSubmitRefreshTimerId, 25000, nullptr);
                }
                break;
            case PluginStoreEventKind::OperationFailed:
                ui_dirty = true;
                if (!ev.is_auto_update || (plugin_mgr_ui_ && plugin_mgr_ui_->is_visible())) {
                    std::string title = ev.plugin_name.empty() ? "Ошибка установки плагина" : ("Ошибка: " + ev.plugin_name);
                    show_notification(title, ev.message, "⚠");
                }
                break;
            case PluginStoreEventKind::PackageReady: {
                bool deferred = false;
                std::string installed_id;
                std::string msg;
                bool ok = plugins_->install_or_update_package(
                    ev.downloaded_file_path, ev.install_meta, true, deferred, installed_id, msg);

                // Clean up temporary plugin download directory safely inside %TEMP%
                if (!ev.temp_root_dir.empty()) {
                    std::error_code ec;
                    fs::path target = fs::weakly_canonical(fs::path(ev.temp_root_dir), ec);
                    fs::path temp_root = fs::weakly_canonical(fs::temp_directory_path(ec), ec);
                    if (!ec && !target.empty() && !temp_root.empty()) {
                        std::wstring fname = target.filename().wstring();
                        if (fname.rfind(L"OvergridPluginDl_", 0) == 0 &&
                            target.wstring().size() > temp_root.wstring().size() &&
                            _wcsnicmp(target.wstring().c_str(), temp_root.wstring().c_str(), temp_root.wstring().size()) == 0) {
                            fs::remove_all(target, ec);
                        }
                    }
                }

                show_notification(ok ? (ev.is_auto_update ? "Плагин автообновлён" : "Плагин установлен")
                                     : "Ошибка установки плагина",
                                  msg, ok ? "✦" : "⚠");
                if (dock_bar_) dock_bar_->update_placement(is_open_);
                sync_all_windows(true);
                ui_dirty = true;
                break;
            }
        }
    }

    if (ui_dirty && plugin_mgr_ui_ && plugin_mgr_ui_->is_visible()) {
        plugin_mgr_ui_->invalidate();
    }
}

void AppController::handle_overgrid_uri(const std::string& uri) {
    if (shutting_down_ || !plugin_store_) return;
    auto parsed = uri_protocol::parse(uri);
    if (parsed.action == uri_protocol::UriAction::None) return;

    if (!is_open_) set_overlay_open(true);

    switch (parsed.action) {
        case uri_protocol::UriAction::OpenBrowser:
            open_plugin_manager(PluginManagerPopup::Tab::Catalog, parsed.value);
            break;
        case uri_protocol::UriAction::InstallPluginId:
        case uri_protocol::UriAction::InstallSource:
            open_plugin_manager(PluginManagerPopup::Tab::Catalog);
            show_notification("Установка по ссылке overgrid://", "Загружаем «" + parsed.value + "»...", "↻");
            plugin_store_->install_from_source_async(parsed.value, cfg_.plugins.registry_urls);
            break;
        case uri_protocol::UriAction::AddRegistry: {
            if (parsed.value.rfind("https://", 0) == 0 || parsed.value.rfind("http://", 0) == 0) {
                auto& list = cfg_.plugins.registry_urls;
                if (std::find(list.begin(), list.end(), parsed.value) == list.end()) {
                    list.push_back(parsed.value);
                    config_store_.save_async(cfg_);
                    show_notification("Реестр добавлен", parsed.value, "🧩");
                }
                open_plugin_manager(PluginManagerPopup::Tab::Catalog);
                plugin_store_->refresh_catalog_async(list, true);
            }
            break;
        }
        default:
            break;
    }
}

void AppController::apply_monitor_bounds() {
    auto mon = monitors_.get(cfg_.monitor_index);
    overlay_->position_on_monitor(mon);
    chrome_->position_on_monitor(mon);
    dock_bar_->update_placement(is_open_);
    toast_->position_on_monitor(mon);
    if (popup_owner_hwnd_ && IsWindow(popup_owner_hwnd_)) {
        SetWindowPos(popup_owner_hwnd_, nullptr, mon.bounds.left, mon.bounds.top, 1, 1,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    sync_tile_chrome();
    raise_top_chrome();
}

void AppController::sync_tile_chrome() {
    if (!chrome_ || !overlay_) return;
    const auto& board = cfg_.active_board();
    auto mon = monitors_.get(cfg_.monitor_index);
    auto ws = overlay_->workspace_rect_dip();
    auto geom = overlay_->current_grid_geometry();
    std::vector<TileChromeItem> items;
    items.reserve(board.tiles.size());
    for (const auto& t : board.tiles) {
        if (fullscreen_tile_id_ && *fullscreen_tile_id_ == t.id) continue;
        bool is_drag = (!drag_tile_id_.empty() && drag_tile_id_ == t.id);
        bool ghost = is_drag && drag_moved_ && !cfg_.sync_window_during_drag;
        RectF r{};
        if (ghost) {
            r = RectF{ ws.x + static_cast<float>(drag_preview_x_), ws.y + static_cast<float>(drag_preview_y_),
                       static_cast<float>(drag_tile_w_), static_cast<float>(drag_tile_h_) };
        } else if (is_drag && drag_moved_ && cfg_.sync_window_during_drag && t.kind == TileKind::Window && t.window_handle) {
            // Lock the cell frame strictly to the docked window's ACTUAL live screen pixels
            // so the border and the inner window can NEVER separate or desync!
            if (auto live_rc = dock_->get_live_visible_rect(t.id)) {
                float s = mon.dpi_scale;
                r = RectF{
                    static_cast<float>(live_rc->left - mon.bounds.left) / s - 1.0f,
                    static_cast<float>(live_rc->top - mon.bounds.top) / s - 1.0f,
                    static_cast<float>(live_rc->right - live_rc->left) / s + 2.0f,
                    static_cast<float>(live_rc->bottom - live_rc->top) / s + 2.0f
                };
            } else {
                r = grid_layout::compute_tile_rect(board, geom, t, ws);
            }
        } else {
            r = grid_layout::compute_tile_rect(board, geom, t, ws);
        }
        std::string title = t.title.empty() ? grid_layout::tile_kind_to_string(t.kind) : t.title;
        items.push_back({ t.id, std::move(title), r, t.z_index, is_drag, ghost });
    }
    chrome_->set_items(std::move(items));
}

void AppController::invalidate_widget_windows() {
    for (auto& [_, w] : widget_windows_) {
        if (w) w->invalidate();
    }
}

void AppController::sync_widget_windows(bool interactive) {
    if (!overlay_ || shutting_down_) return;
    const auto& board = cfg_.active_board();
    auto mon = monitors_.get(cfg_.monitor_index);
    auto ws = overlay_->workspace_rect_dip();
    auto geom = overlay_->current_grid_geometry();

    // Remove widget windows for tiles no longer on the active board
    std::vector<std::string> stale;
    for (const auto& [tid, _] : widget_windows_) {
        const auto* t = board.find_tile(tid);
        if (!t || t->kind == TileKind::Window) stale.push_back(tid);
    }
    for (const auto& tid : stale) {
        widget_windows_.erase(tid);
        std::erase_if(surface_to_tile_, [&](const auto& kv) { return kv.second == tid; });
    }

    for (const auto& t : board.tiles) {
        if (t.kind == TileKind::Window) continue;

        auto it = widget_windows_.find(t.id);
        if (it == widget_windows_.end()) {
            auto w = std::make_unique<WidgetTileWindow>(
                gpu_, cfg_, theme_, *plugins_, *widgets_, t.id,
                WidgetTileWindow::Callbacks{
                    .on_activated = [this](const std::string& tid) {
                        if (!is_open_ || shutting_down_) return;
                        if (auto* tile = cfg_.active_board().find_tile(tid)) {
                            tile->z_index = ++z_counter_;
                        }
                        if (context_menu_ && context_menu_->is_visible()) context_menu_->close_menu();
                        if (bubble_) bubble_->close_bubble(true);
                        if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
                        sync_tile_chrome();
                        raise_top_chrome();
                    },
                    .on_notes_changed = [this] { config_store_.save_async(cfg_); },
                    .on_anim_needed = [this] { update_animation_timer_state(); },
                    .on_escape_unhandled = [this](const std::string& tid) {
                        if (fullscreen_tile_id_ && *fullscreen_tile_id_ == tid) {
                            set_tile_fullscreen(tid, false);
                        } else if (auto wit = widget_windows_.find(tid); wit != widget_windows_.end() && wit->second) {
                            wit->second->set_plugin_focus(false);
                        }
                    }
                });
            if (!w->create(hinst_)) continue;
            it = widget_windows_.emplace(t.id, std::move(w)).first;
        }

        // If dragging with sync_window_during_drag OFF, keep widget at its original position until drop
        if (interactive && !cfg_.sync_window_during_drag && !drag_tile_id_.empty() && drag_tile_id_ == t.id) {
            continue;
        }

        float tile_alpha = 1.0f;
        if (!is_open_) {
            int eff = t.effective_hidden_opacity(cfg_.hidden_opacity);
            tile_alpha = eff > 0 ? (eff / 100.0f) : 0.0f;
        }

        bool is_fs = (fullscreen_tile_id_ && *fullscreen_tile_id_ == t.id);
        int px = 0, py = 0, pw = 0, ph = 0;
        if (is_fs) {
            px = mon.bounds.left;
            py = mon.bounds.top;
            pw = mon.bounds.right - mon.bounds.left;
            ph = mon.bounds.bottom - mon.bounds.top;
        } else {
            RectF r = grid_layout::compute_tile_rect(board, geom, t, ws);
            px = mon.bounds.left + static_cast<int>(std::lround(r.x * mon.dpi_scale));
            py = mon.bounds.top + static_cast<int>(std::lround(r.y * mon.dpi_scale));
            pw = static_cast<int>(std::lround(r.w * mon.dpi_scale));
            ph = static_cast<int>(std::lround(r.h * mon.dpi_scale));
        }
        bool is_drag = (!drag_tile_id_.empty() && drag_tile_id_ == t.id);

        it->second->sync_state(px, py, pw, ph, mon.dpi_scale, is_open_, tile_alpha, is_drag);
    }
}

void AppController::schedule_dock_settle(UINT delay_ms) {
    if (!overlay_ || !overlay_->hwnd() || shutting_down_) return;
    SetTimer(overlay_->hwnd(), kDockSettleTimerId, delay_ms, nullptr);
}

void AppController::sync_all_windows(bool force, bool interactive) {
    if (shutting_down_) return;

    if (interactive) {
        // Always update GPU chrome, widget windows & overlay immediately so cell tracks cursor at 0ms lag!
        sync_tile_chrome();
        sync_widget_windows(true);
        overlay_->invalidate();

        bool is_drag_move = !drag_tile_id_.empty() && drag_moved_;
        if (!is_drag_move) {
            double now = now_seconds();
            if (!force && (now - last_interactive_sync_sec_) < 0.012) {
                pending_interactive_sync_ = true;
                if (!interactive_flush_armed_ && overlay_ && overlay_->hwnd()) {
                    SetTimer(overlay_->hwnd(), kInteractiveFlushTimerId, 14, nullptr);
                    interactive_flush_armed_ = true;
                }
                return;
            }
            last_interactive_sync_sec_ = now;
        }
        pending_interactive_sync_ = false;
        if (interactive_flush_armed_ && overlay_ && overlay_->hwnd()) {
            KillTimer(overlay_->hwnd(), kInteractiveFlushTimerId);
            interactive_flush_armed_ = false;
        }
    } else {
        pending_interactive_sync_ = false;
        if (interactive_flush_armed_ && overlay_ && overlay_->hwnd()) {
            KillTimer(overlay_->hwnd(), kInteractiveFlushTimerId);
            interactive_flush_armed_ = false;
        }
        sync_widget_windows(false);
    }

    const auto& board = cfg_.active_board();

    sync_rects_.clear();
    sync_opacities_.clear();
    sync_vis_hidden_.clear();

    for (const auto& t : board.tiles) {
        sync_vis_hidden_[t.id] = t.visible_when_hidden;
        sync_opacities_[t.id] = t.effective_hidden_opacity(cfg_.hidden_opacity);
        if (t.kind == TileKind::Window && t.window_handle) {
            sync_rects_[t.id] = overlay_->tile_rect_screen_px(t);
        }
    }

    HWND top_barrier = nullptr;
    if (is_open_) {
        if (chrome_ && chrome_->is_visible()) top_barrier = chrome_->hwnd();
        else if (dock_bar_ && dock_bar_->is_visible()) top_barrier = dock_bar_->hwnd();
        else if (popup_owner_hwnd_ && IsWindowVisible(popup_owner_hwnd_)) top_barrier = popup_owner_hwnd_;
    }
    dock_->set_top_barrier_hwnd(top_barrier);
    dock_->sync_all(is_open_, cfg_.hidden_opacity, sync_rects_, sync_opacities_, sync_vis_hidden_, force, interactive);
    if (!interactive) {
        sync_tile_chrome();
        raise_top_chrome();
        overlay_->invalidate();
        if (force && is_open_ && !sync_rects_.empty()) {
            schedule_dock_settle(110);
        }
    }
}

LRESULT CALLBACK AppController::popup_owner_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    AppController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = reinterpret_cast<AppController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (msg == WM_WINDOWPOSCHANGING && self && self->popup_owner_zorder_unlock_depth_ == 0 && lparam) {
        auto* wp = reinterpret_cast<WINDOWPOS*>(lparam);
        wp->flags |= SWP_NOZORDER;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void AppController::create_popup_owner_window() {
    if (popup_owner_hwnd_ && IsWindow(popup_owner_hwnd_)) return;
    constexpr const wchar_t* kPopupOwnerClass = L"OvergridNativePopupOwner";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(hinst_, kPopupOwnerClass, &wc)) {
        wc.lpfnWndProc = &AppController::popup_owner_wnd_proc;
        wc.hInstance = hinst_;
        wc.lpszClassName = kPopupOwnerClass;
        RegisterClassExW(&wc);
    }
    ++popup_owner_zorder_unlock_depth_;
    popup_owner_hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        kPopupOwnerClass, L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, hinst_, this);
    if (popup_owner_hwnd_) {
        SetLayeredWindowAttributes(popup_owner_hwnd_, 0, 0, LWA_ALPHA);
        ShowWindow(popup_owner_hwnd_, SW_SHOWNOACTIVATE);
    }
    --popup_owner_zorder_unlock_depth_;
}

void AppController::destroy_popup_owner_window() {
    if (popup_owner_hwnd_) {
        HWND h = popup_owner_hwnd_;
        popup_owner_hwnd_ = nullptr;
        if (IsWindow(h)) DestroyWindow(h);
    }
}

bool AppController::is_internal_host_hwnd(HWND hwnd) const {
    if (!hwnd) return false;
    if (hwnd == popup_owner_hwnd_) return true;
    if (overlay_ && hwnd == overlay_->hwnd()) return true;
    if (chrome_ && hwnd == chrome_->hwnd()) return true;
    if (dock_bar_ && (hwnd == dock_bar_->hwnd() || hwnd == dock_bar_->edge_trigger_hwnd())) return true;
    if (toast_ && hwnd == toast_->hwnd()) return true;
    if (bubble_ && hwnd == bubble_->hwnd()) return true;
    if (picker_ && hwnd == picker_->hwnd()) return true;
    if (plugin_mgr_ui_ && hwnd == plugin_mgr_ui_->hwnd()) return true;
    if (board_name_ui_ && hwnd == board_name_ui_->hwnd()) return true;
    if (context_menu_ && hwnd == context_menu_->hwnd()) return true;
    for (const auto& [_, w] : widget_windows_) {
        if (w && hwnd == w->hwnd()) return true;
    }
    return false;
}

bool AppController::register_plugin_popup(const std::string& plugin_id, HWND popup_hwnd) {
    if (shutting_down_ || plugin_id.empty() || !popup_hwnd || !IsWindow(popup_hwnd)) return false;
    if ((GetWindowLongPtrW(popup_hwnd, GWL_STYLE) & WS_CHILD) != 0) return false;
    if (is_internal_host_hwnd(popup_hwnd)) return false;

    {
        std::lock_guard lock(plugin_popups_mu_);
        std::erase_if(plugin_popups_, [&](const PluginPopupEntry& e) {
            return !e.hwnd || !IsWindow(e.hwnd) || e.hwnd == popup_hwnd;
        });
        // Most recently registered / bumped popup sits at the top of the plugin popup layer
        plugin_popups_.insert(plugin_popups_.begin(), PluginPopupEntry{ plugin_id, popup_hwnd });
    }

    if (GetCurrentThreadId() == ui_thread_id_) {
        if ((GetWindowLongPtrW(popup_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
            SetWindowPos(popup_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        raise_top_chrome();
    } else if (overlay_ && overlay_->hwnd()) {
        PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgSyncZOrder, 0, 0);
    }
    return true;
}

void AppController::unregister_plugin_popup(const std::string& plugin_id, HWND popup_hwnd) {
    bool removed = false;
    {
        std::lock_guard lock(plugin_popups_mu_);
        size_t before = plugin_popups_.size();
        if (!popup_hwnd) {
            std::erase_if(plugin_popups_, [&](const PluginPopupEntry& e) {
                return e.plugin_id == plugin_id;
            });
        } else {
            std::erase_if(plugin_popups_, [&](const PluginPopupEntry& e) {
                return e.hwnd == popup_hwnd && (plugin_id.empty() || e.plugin_id == plugin_id);
            });
        }
        removed = (plugin_popups_.size() != before);
    }
    if (!removed || shutting_down_) return;

    if (GetCurrentThreadId() == ui_thread_id_) {
        raise_top_chrome();
    } else if (overlay_ && overlay_->hwnd()) {
        PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgSyncZOrder, 0, 0);
    }
}

bool AppController::is_registered_plugin_popup(HWND hwnd) const {
    if (!hwnd) return false;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (!root) root = hwnd;
    if (popup_owner_hwnd_ && GetWindow(root, GW_OWNER) == popup_owner_hwnd_) return true;

    std::lock_guard lock(plugin_popups_mu_);
    for (const auto& e : plugin_popups_) {
        if (e.hwnd == hwnd || e.hwnd == root) return true;
    }
    return false;
}

bool AppController::is_point_in_plugin_popup(int sx, int sy) const {
    {
        std::lock_guard lock(plugin_popups_mu_);
        for (const auto& e : plugin_popups_) {
            if (!e.hwnd || !IsWindow(e.hwnd) || !IsWindowVisible(e.hwnd)) continue;
            RECT rc{};
            if (GetWindowRect(e.hwnd, &rc) &&
                sx >= rc.left && sx <= rc.right && sy >= rc.top && sy <= rc.bottom) {
                return true;
            }
        }
    }
    if (popup_owner_hwnd_) {
        HWND under = WindowFromPoint(POINT{ sx, sy });
        if (under) {
            HWND root = GetAncestor(under, GA_ROOT);
            if (!root) root = under;
            if (root != popup_owner_hwnd_ && GetWindow(root, GW_OWNER) == popup_owner_hwnd_) {
                return true;
            }
        }
    }
    return false;
}

bool AppController::is_plugin_popup_foreground() const {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindow(fg)) return false;
    return is_registered_plugin_popup(fg);
}

void AppController::raise_top_chrome() {
    if (shutting_down_) return;

    if (is_open_ && overlay_ && dock_bar_) {
        overlay_->set_edge_indicator_visible(cfg_.dock_bar_auto_hide && !dock_bar_->is_auto_revealed());
    }

    // Snapshot visible registered plugin popups and prune destroyed HWNDs
    std::vector<HWND> active_plugin_popups;
    {
        std::lock_guard lock(plugin_popups_mu_);
        std::erase_if(plugin_popups_, [](const PluginPopupEntry& e) {
            return !e.hwnd || !IsWindow(e.hwnd);
        });
        active_plugin_popups.reserve(plugin_popups_.size());
        for (const auto& e : plugin_popups_) {
            if (IsWindowVisible(e.hwnd)) {
                active_plugin_popups.push_back(e.hwnd);
            }
        }
    }

    // Strict top-to-bottom 4-layer Z-order hierarchy:
    //   Layer 1: Popups / Context Menus / Plugin Popups (Toast -> ContextMenu -> Plugin Popups ->
    //            PopupOwner -> TileBubble -> BoardName -> TilePicker -> PluginManager)
    //   (Fullscreen widget tile, if active — below Layer 1 popups, above Layer 2 DockBar)
    //   Layer 2: DockBar -> EdgeTrigger
    //   Layer 3: Windows / Tiles (TileChrome -> Docked Windows & WidgetTileWindows by z_index desc)
    //   Layer 4: Board Backdrop (OverlayWindow — strictly last, never above DockBar/tiles/popups)
    std::vector<HWND> stack;
    stack.reserve(32 + cfg_.active_board().tiles.size() + active_plugin_popups.size());
    auto push_visible = [&](HWND h) {
        if (!h || !IsWindow(h) || !IsWindowVisible(h)) return;
        if (std::find(stack.begin(), stack.end(), h) != stack.end()) return;
        stack.push_back(h);
    };

    // Layer 1: Popups / Context Menus / Plugin Popups
    if (toast_) push_visible(toast_->hwnd());
    if (is_open_ && context_menu_) push_visible(context_menu_->hwnd());
    for (HWND ph : active_plugin_popups) push_visible(ph);
    if (popup_owner_hwnd_) push_visible(popup_owner_hwnd_);
    if (is_open_) {
        if (bubble_) push_visible(bubble_->hwnd());
        if (board_name_ui_) push_visible(board_name_ui_->hwnd());
        if (picker_) push_visible(picker_->hwnd());
        if (plugin_mgr_ui_) push_visible(plugin_mgr_ui_->hwnd());

        // Fullscreen widget sits below Layer 1 popups/menus/toasts and above Layer 2 DockBar
        if (fullscreen_tile_id_) {
            if (auto it = widget_windows_.find(*fullscreen_tile_id_); it != widget_windows_.end() && it->second) {
                push_visible(it->second->hwnd());
            }
        }

        // Layer 2: DockBar & auto-hide edge trigger
        if (dock_bar_) {
            push_visible(dock_bar_->hwnd());
            push_visible(dock_bar_->edge_trigger_hwnd());
        }

        // Layer 3: TileChrome directly above tiles
        if (chrome_) push_visible(chrome_->hwnd());
    }

    // Layer 3: All active board tiles (docked windows AND widget tiles) in descending z_index order
    const auto& board = cfg_.active_board();
    std::vector<const TileItem*> ordered;
    ordered.reserve(board.tiles.size());
    for (const auto& t : board.tiles) {
        if (is_open_ && fullscreen_tile_id_ && *fullscreen_tile_id_ == t.id) continue;
        ordered.push_back(&t);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const TileItem* a, const TileItem* b) {
        return a->z_index > b->z_index;
    });
    for (const auto* t : ordered) {
        if (t->kind == TileKind::Window) {
            if (t->window_handle) {
                if (HWND dh = dock_->get_active_docked_handle(t->id)) push_visible(dh);
            }
        } else {
            if (auto it = widget_windows_.find(t->id); it != widget_windows_.end() && it->second) {
                push_visible(it->second->hwnd());
            }
        }
    }

    // Layer 4: Board backdrop strictly at the very bottom (even during HUD close fade-out)
    if (overlay_) push_visible(overlay_->hwnd());

    if (stack.empty()) return;

    // Unlock host Z-order guards on all managed windows strictly for the duration of this sync
    struct HostZOrderScope {
        AppController& app;
        explicit HostZOrderScope(AppController& a) : app(a) {
            if (app.overlay_) app.overlay_->allow_host_zorder_change();
            if (app.dock_bar_) app.dock_bar_->allow_host_zorder_change();
            if (app.chrome_) app.chrome_->allow_host_zorder_change();
            for (auto& [_, w] : app.widget_windows_) {
                if (w) w->allow_host_zorder_change();
            }
            ++app.popup_owner_zorder_unlock_depth_;
        }
        ~HostZOrderScope() {
            --app.popup_owner_zorder_unlock_depth_;
            for (auto& [_, w] : app.widget_windows_) {
                if (w) w->disallow_host_zorder_change();
            }
            if (app.chrome_) app.chrome_->disallow_host_zorder_change();
            if (app.dock_bar_) app.dock_bar_->disallow_host_zorder_change();
            if (app.overlay_) app.overlay_->disallow_host_zorder_change();
        }
    } zorder_scope(*this);

    constexpr UINT kZFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    const DWORD cur_tid = GetCurrentThreadId();
    HWND prev = HWND_TOPMOST;

    auto ensure_topmost = [&](HWND h) -> bool {
        if ((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) return true;
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, kZFlags);
        return (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    };

    // Place the topmost layer at HWND_TOPMOST and insert every subsequent layer strictly below
    // its predecessor (hWndInsertAfter = prev). Contiguous same-thread runs are batched atomically
    // via BeginDeferWindowPos / DeferWindowPos / EndDeferWindowPos to eliminate intermediate flicker.
    size_t i = 0;
    while (i < stack.size()) {
        DWORD tid0 = GetWindowThreadProcessId(stack[i], nullptr);
        if (tid0 == cur_tid) {
            size_t run_end = i;
            while (run_end < stack.size() && GetWindowThreadProcessId(stack[run_end], nullptr) == cur_tid) {
                ++run_end;
            }

            // Ensure every window in the run sits in the TopMost band before relative chaining
            bool promoted_any = false;
            for (size_t k = i; k < run_end; ++k) {
                if ((GetWindowLongPtrW(stack[k], GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
                    ensure_topmost(stack[k]);
                    promoted_any = true;
                }
            }

            // Fast-path: check if the entire same-thread run is already strictly ordered below `prev`
            bool run_needs_move = promoted_any;
            if (!run_needs_move) {
                HWND expected_prev = prev;
                for (size_t k = i; k < run_end; ++k) {
                    HWND hk = stack[k];
                    if (expected_prev == HWND_TOPMOST) {
                        if (GetTopWindow(nullptr) != hk) {
                            run_needs_move = true;
                            break;
                        }
                    } else if (GetWindow(hk, GW_HWNDPREV) != expected_prev) {
                        run_needs_move = true;
                        break;
                    }
                    if ((GetWindowLongPtrW(hk, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
                        expected_prev = hk;
                    }
                }
            }

            if (!run_needs_move) {
                for (size_t k = i; k < run_end; ++k) {
                    if ((GetWindowLongPtrW(stack[k], GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
                        prev = stack[k];
                    }
                }
                i = run_end;
                continue;
            }

            bool batch_ok = false;
            if (run_end - i >= 2) {
                HDWP hdwp = BeginDeferWindowPos(static_cast<int>(run_end - i));
                if (hdwp) {
                    HWND run_prev = prev;
                    for (size_t k = i; k < run_end && hdwp; ++k) {
                        HWND hk = stack[k];
                        hdwp = DeferWindowPos(hdwp, hk, run_prev, 0, 0, 0, 0, kZFlags);
                        if ((GetWindowLongPtrW(hk, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
                            run_prev = hk;
                        }
                    }
                    if (hdwp && EndDeferWindowPos(hdwp)) {
                        prev = run_prev;
                        batch_ok = true;
                    }
                }
            }

            if (!batch_ok) {
                for (size_t k = i; k < run_end; ++k) {
                    HWND hk = stack[k];
                    if (prev == HWND_TOPMOST || GetWindow(hk, GW_HWNDPREV) != prev) {
                        SetWindowPos(hk, prev, 0, 0, 0, 0, kZFlags);
                    }
                    if ((GetWindowLongPtrW(hk, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
                        prev = hk;
                    }
                }
            }
            i = run_end;
        } else {
            // Cross-process / cross-thread window (e.g. docked external app or worker-thread plugin popup)
            HWND h = stack[i];
            bool is_topmost = ensure_topmost(h);
            if (is_topmost) {
                if (prev == HWND_TOPMOST || GetWindow(h, GW_HWNDPREV) != prev) {
                    SetWindowPos(h, prev, 0, 0, 0, 0, kZFlags);
                }
                // Only advance `prev` if the window actually remains in the TopMost band (guards against UIPI)
                if ((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
                    prev = h;
                }
            }
            ++i;
        }
    }
}

void AppController::open_picker_for_cell(int row, int col) {
    picker_->open(monitors_.get(cfg_.monitor_index), dock_->get_docked_handles(), false, "",
                  [this, row, col](std::optional<TilePickerPopup::Result> res) {
        suppress_fg_z_bump_until_ = now_seconds() + 0.45;
        if (res) add_tile_from_picker(*res, std::make_pair(row, col), std::nullopt);
        raise_top_chrome();
    });
    raise_top_chrome();
    update_animation_timer_state();
}

void AppController::open_picker_for_free(std::optional<PointF> pos_dip) {
    picker_->open(monitors_.get(cfg_.monitor_index), dock_->get_docked_handles(), false, "",
                  [this, pos_dip](std::optional<TilePickerPopup::Result> res) {
        suppress_fg_z_bump_until_ = now_seconds() + 0.45;
        if (res) {
            auto& b = cfg_.active_board();
            std::optional<std::pair<int, int>> cell;
            if (!pos_dip && !b.is_board_mode) cell = grid_layout::find_first_free_cell(b);
            add_tile_from_picker(*res, cell, pos_dip);
        }
        raise_top_chrome();
    });
    raise_top_chrome();
    update_animation_timer_state();
}

void AppController::open_rebind_picker(const std::string& tile_id) {
    std::string hint;
    if (auto* t = cfg_.active_board().find_tile(tile_id)) hint = t->last_process_name;
    picker_->open(monitors_.get(cfg_.monitor_index), dock_->get_docked_handles(), true, hint,
                  [this, tile_id](std::optional<TilePickerPopup::Result> res) {
        suppress_fg_z_bump_until_ = now_seconds() + 0.45;
        if (res && res->window) {
            if (auto* t = cfg_.active_board().find_tile(tile_id)) {
                if (dock_->dock_window(cfg_.active_board().id, t->id, res->window->handle, res->window->process_name, res->window->title)) {
                    t->window_handle = res->window->handle;
                    t->title = res->window->title;
                    t->last_process_name = res->window->process_name;
                    t->last_window_title_hint = res->window->title;
                    t->z_index = ++z_counter_;
                    config_store_.save_async(cfg_);
                    sync_all_windows(true);
                    if (IsWindow(t->window_handle)) SetForegroundWindow(t->window_handle);
                }
            }
        }
        raise_top_chrome();
    });
    raise_top_chrome();
    update_animation_timer_state();
}

bool AppController::add_tile_from_picker(const TilePickerPopup::Result& res,
                                         std::optional<std::pair<int, int>> grid_cell,
                                         std::optional<PointF> free_pos) {
    auto& board = cfg_.active_board();
    TileItem tile;
    tile.kind = res.kind;
    tile.z_index = ++z_counter_;

    if (res.kind == TileKind::Window && res.window) {
        tile.title = res.window->title;
        tile.last_process_name = res.window->process_name;
        tile.last_window_title_hint = res.window->title;
        tile.window_handle = res.window->handle;
        if (!dock_->dock_window(board.id, tile.id, res.window->handle, res.window->process_name, res.window->title)) {
            return false;
        }
    } else if (res.kind == TileKind::MediaWidget) {
        tile.title = "Медиа-пульт";
    } else if (res.kind == TileKind::NotesWidget) {
        tile.title = "Заметки";
    } else if (res.kind == TileKind::TimerWidget) {
        tile.title = "Таймер";
    } else if (res.kind == TileKind::PluginWidget) {
        tile.title = res.plugin_widget_name;
        tile.plugin_widget_type_id = res.plugin_widget_type_id;
    }

    if (grid_cell && !board.is_board_mode) {
        tile.is_free_positioned = false;
        tile.row = grid_cell->first;
        tile.col = grid_cell->second;
    } else {
        tile.is_free_positioned = true;
        double w = res.kind == TileKind::PluginWidget ? res.plugin_default_w : (res.kind == TileKind::Window ? 520.0 : 340.0);
        double h = res.kind == TileKind::PluginWidget ? res.plugin_default_h : (res.kind == TileKind::Window ? 360.0 : 220.0);
        tile.custom_width = w;
        tile.custom_height = h;
        if (free_pos) {
            clamp_free_position(tile, free_pos->x - w * 0.5, free_pos->y - h * 0.5, w, h, tile.free_x, tile.free_y);
        } else {
            double off = 70.0 + ((sticker_cascade_++) % 8) * 34.0;
            clamp_free_position(tile, off, off + 30.0, w, h, tile.free_x, tile.free_y);
        }
    }

    suppress_fg_z_bump_until_ = now_seconds() + 0.50;
    HWND newly_added_hwnd = (tile.kind == TileKind::Window) ? tile.window_handle : nullptr;
    bool is_plugin_widget = (tile.kind == TileKind::PluginWidget);
    std::string new_tid = tile.id;
    std::string new_pwt = tile.plugin_widget_type_id;
    board.tiles.push_back(std::move(tile));
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    sync_all_windows(true);
    if (is_plugin_widget && plugins_) {
        if (const auto* added = cfg_.active_board().find_tile(new_tid)) {
            OvergridTileSnapshot snap = build_tile_snapshot(*added);
            plugins_->notify_tile_created(new_pwt, new_tid, snap);
            sync_plugin_tile_visibility();
        }
    }
    if (newly_added_hwnd && IsWindow(newly_added_hwnd) && is_open_) {
        SetForegroundWindow(newly_added_hwnd);
    }
    raise_top_chrome();
    render_dirty_windows();
    update_animation_timer_state();
    return true;
}

void AppController::remove_tile(const std::string& tile_id) {
    if (context_menu_) context_menu_->close_menu(true);
    if (bubble_) bubble_->close_bubble(true);
    if (fullscreen_tile_id_ && *fullscreen_tile_id_ == tile_id) {
        fullscreen_tile_id_.reset();
    }
    std::string removed_pwt;
    if (const auto* t = cfg_.active_board().find_tile(tile_id); t && t->kind == TileKind::PluginWidget) {
        removed_pwt = t->plugin_widget_type_id;
    }
    if (!removed_pwt.empty() && plugins_) {
        plugins_->notify_tile_destroyed(removed_pwt, tile_id);
        last_tile_vis_.erase(tile_id);
    }
    dock_->undock_window(tile_id);
    widgets_->remove_tile(tile_id);
    auto& tiles = cfg_.active_board().tiles;
    std::erase_if(tiles, [&](const TileItem& t) { return t.id == tile_id; });
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    sync_all_windows(true);
}

void AppController::switch_board(const std::string& board_id) {
    if (board_id == cfg_.active_board_id) return;
    if (hooks_.has_subscribers(OVERGRID_HOOK_BOARD_SWITCHING)) {
        OvergridBoardSwitchCtx ctx{ cfg_.active_board_id.c_str(), board_id.c_str(), 0 };
        hooks_.invoke(OVERGRID_HOOK_BOARD_SWITCHING, &ctx);
        if (ctx.cancel) return;
    }
    if (context_menu_) context_menu_->close_menu();
    if (bubble_) bubble_->close_bubble();
    fullscreen_tile_id_.reset();
    clear_widget_focus();
    cfg_.active_board_id = board_id;
    cfg_.ensure_valid();
    dock_->set_active_board(cfg_.active_board_id);
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    dock_bar_->update_placement(is_open_);
    sync_all_windows(true);
    sync_plugin_tile_visibility();
}

void AppController::bring_all_tiles_in_screen() {
    auto& board = cfg_.active_board();
    RectF ws = overlay_->workspace_rect_dip();
    for (auto& t : board.tiles) {
        if (!t.is_free_positioned) continue;
        double w = t.custom_width.value_or(420.0);
        double h = t.custom_height.value_or(300.0);
        t.free_x = std::round(std::clamp(t.free_x, 0.0, std::max(0.0, static_cast<double>(ws.w) - w)));
        t.free_y = std::round(std::clamp(t.free_y, 0.0, std::max(0.0, static_cast<double>(ws.h) - h)));
    }
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    sync_all_windows(true);
    show_notification("Окна возвращены", "Все ячейки перемещены внутрь границ экрана", "⚓");
}

void AppController::reset_grid_weights() {
    auto& b = cfg_.active_board();
    b.column_weights.assign(static_cast<size_t>(b.grid_columns), 1.0);
    b.row_weights.assign(static_cast<size_t>(b.grid_rows), 1.0);
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    sync_all_windows(true);
    show_notification("Сетка сброшена", "Пропорции столбцов и строк выровнены", "↺");
}

void AppController::detach_grid_tile(TileItem& tile, bool preserve_exact) {
    if (tile.is_free_positioned) return;
    auto ws = overlay_->workspace_rect_dip();
    auto r = overlay_->compute_tile_rect_dip(tile);
    tile.is_free_positioned = true;
    tile.free_x = preserve_exact ? static_cast<double>(r.x - ws.x) : std::round(r.x - ws.x);
    tile.free_y = preserve_exact ? static_cast<double>(r.y - ws.y) : std::round(r.y - ws.y);
    tile.custom_width = std::max<double>(140.0, preserve_exact ? static_cast<double>(r.w) : std::round(r.w));
    tile.custom_height = std::max<double>(110.0, preserve_exact ? static_cast<double>(r.h) : std::round(r.h));
    tile.z_index = ++z_counter_;
}

void AppController::clamp_free_position(const TileItem& tile, double raw_x, double raw_y, double w, double h,
                                        double& out_x, double& out_y, bool round_coords) {
    RectF ws = overlay_->workspace_rect_dip();
    double bw = std::max(300.0, static_cast<double>(ws.w));
    double bh = std::max(200.0, static_cast<double>(ws.h));
    if (cfg_.active_board().is_tile_anchored(tile)) {
        out_x = std::clamp(raw_x, 0.0, std::max(0.0, bw - w));
        out_y = std::clamp(raw_y, 0.0, std::max(0.0, bh - h));
    } else {
        out_x = std::clamp(raw_x, -(w - 44.0), bw - 44.0);
        out_y = std::clamp(raw_y, -(h - 32.0), bh - 28.0);
    }
    if (round_coords) {
        out_x = std::round(out_x);
        out_y = std::round(out_y);
    }
}

OvergridTileSnapshot AppController::build_tile_snapshot(const TileItem& t) const {
    RectF r = overlay_ ? overlay_->compute_tile_rect_dip(t) : RectF{};
    snap_id_ = t.id;
    snap_title_ = t.title;
    snap_kind_ = grid_layout::tile_kind_to_string(t.kind);
    snap_pwt_ = t.plugin_widget_type_id;
    snap_proc_ = t.last_process_name;
    return OvergridTileSnapshot{
        snap_id_.c_str(), snap_title_.c_str(), snap_kind_.c_str(), snap_pwt_.c_str(),
        t.is_free_positioned ? 1 : 0,
        cfg_.active_board().is_tile_anchored(t) ? 1 : 0,
        r.x, r.y, r.w, r.h,
        reinterpret_cast<uintptr_t>(t.window_handle),
        snap_proc_.c_str()
    };
}

std::optional<OvergridTileSnapshot> AppController::build_tile_snapshot_by_id(const std::string& id) const {
    if (const auto* t = cfg_.active_board().find_tile(id)) return build_tile_snapshot(*t);
    return std::nullopt;
}

bool AppController::on_space_drag_start(int sx, int sy) {
    if (!is_open_ || shutting_down_ || fullscreen_tile_id_) return false;
    if (dock_bar_->is_recording_hotkey() || dock_bar_->contains_screen_point(sx, sy)) return false;
    if (bubble_->contains_screen_point(sx, sy)) return false;
    if (is_point_in_plugin_popup(sx, sy)) return false;
    if (context_menu_ && context_menu_->is_visible()) context_menu_->close_menu();
    if (picker_->is_visible() || plugin_mgr_ui_->is_visible() || board_name_ui_->is_visible()) return false;

    auto mon = monitors_.get(cfg_.monitor_index);
    float dx = static_cast<float>(sx - mon.bounds.left) / mon.dpi_scale;
    float dy = static_cast<float>(sy - mon.bounds.top) / mon.dpi_scale;

    auto& board = cfg_.active_board();
    auto ws = overlay_->workspace_rect_dip();
    auto geom = overlay_->current_grid_geometry();

    // Hit-test tiles front-most first (strictly matching visual Z-order)
    std::vector<TileItem*> cands;
    for (auto& t : board.tiles) cands.push_back(&t);
    std::stable_sort(cands.begin(), cands.end(), [](const TileItem* a, const TileItem* b) {
        return a->z_index > b->z_index;
    });

    for (auto* t : cands) {
        RectF r = grid_layout::compute_tile_rect(board, geom, *t, ws);
        if (r.contains(dx, dy)) {
            drag_tile_id_ = t->id;
            drag_start_mx_ = sx;
            drag_start_my_ = sy;
            drag_start_x_ = t->is_free_positioned ? t->free_x : (r.x - ws.x);
            drag_start_y_ = t->is_free_positioned ? t->free_y : (r.y - ws.y);
            drag_preview_x_ = drag_start_x_;
            drag_preview_y_ = drag_start_y_;
            drag_tile_w_ = std::max<double>(140.0, static_cast<double>(r.w));
            drag_tile_h_ = std::max<double>(110.0, static_cast<double>(r.h));
            drag_moved_ = false;
            t->z_index = ++z_counter_;
            for (auto& [_, w] : widget_windows_) {
                if (w) w->cancel_pointer_capture();
            }
            if (bubble_) bubble_->close_bubble(true);
            if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
            overlay_->set_drag_tile(drag_tile_id_, cfg_.sync_window_during_drag);
            sync_tile_chrome();
            raise_top_chrome();
            if (chrome_) chrome_->render_if_needed();
            if (overlay_) overlay_->render_if_needed();
            return true;
        }
    }
    return false;
}

void AppController::on_space_drag_move(int sx, int sy) {
    if (drag_tile_id_.empty()) return;
    pending_drag_mx_ = sx;
    pending_drag_my_ = sy;
    drag_move_pending_ = true;
    if (!drag_move_posted_ && overlay_ && overlay_->hwnd()) {
        drag_move_posted_ = true;
        PostMessageW(overlay_->hwnd(), OverlayWindow::kMsgDragMove, 0, 0);
    }
}

void AppController::process_pending_global_mouse_move() {
    hover_move_posted_ = false;
    if (!hover_move_pending_ || shutting_down_) return;
    hover_move_pending_ = false;

    int sx = pending_hover_mx_;
    int sy = pending_hover_my_;
    POINT live_pt{};
    if (GetCursorPos(&live_pt)) {
        sx = live_pt.x;
        sy = live_pt.y;
    }

    if (dock_bar_) dock_bar_->on_global_mouse_move(sx, sy);
    if (chrome_) chrome_->on_global_mouse_move(sx, sy);
    if (overlay_) overlay_->on_global_mouse_move(sx, sy);
}

void AppController::process_pending_drag_move() {
    drag_move_posted_ = false;
    if (drag_tile_id_.empty() || !drag_move_pending_) return;
    drag_move_pending_ = false;

    auto* tile = cfg_.active_board().find_tile(drag_tile_id_);
    if (!tile) return;

    int sx = pending_drag_mx_;
    int sy = pending_drag_my_;
    POINT live_pt{};
    if (GetCursorPos(&live_pt)) {
        sx = live_pt.x;
        sy = live_pt.y;
    }

    int dx_px = sx - drag_start_mx_;
    int dy_px = sy - drag_start_my_;
    bool just_detached = false;
    if (!drag_moved_) {
        if (std::abs(dx_px) < 3 && std::abs(dy_px) < 3) return;
        drag_moved_ = true;
        if (cfg_.sync_window_during_drag) {
            bool was_grid = !tile->is_free_positioned;
            detach_grid_tile(*tile, true);
            just_detached = was_grid;
            raise_top_chrome();
        }
    }

    float s = monitors_.get(cfg_.monitor_index).dpi_scale;
    double prop_x = drag_start_x_ + static_cast<double>(dx_px) / s;
    double prop_y = drag_start_y_ + static_cast<double>(dy_px) / s;

    if (hooks_.has_subscribers(OVERGRID_HOOK_TILE_MOVING)) {
        OvergridTileMoveCtx ctx{ build_tile_snapshot(*tile), prop_x, prop_y,
                                 cfg_.active_board().is_tile_anchored(*tile) ? 1 : 0, 0 };
        hooks_.invoke(OVERGRID_HOOK_TILE_MOVING, &ctx);
        if (ctx.cancel) return;
        prop_x = ctx.proposed_x;
        prop_y = ctx.proposed_y;
    }

    double w = tile->custom_width.value_or(drag_tile_w_);
    double h = tile->custom_height.value_or(drag_tile_h_);
    double clamped_x = 0.0, clamped_y = 0.0;
    clamp_free_position(*tile, prop_x, prop_y, w, h, clamped_x, clamped_y, false);
    drag_preview_x_ = clamped_x;
    drag_preview_y_ = clamped_y;

    if (cfg_.sync_window_during_drag) {
        tile->free_x = clamped_x;
        tile->free_y = clamped_y;

        if (tile->kind == TileKind::Window && tile->window_handle) {
            // 1. Move the docked window synchronously FIRST (exact 1px precision, SWP_NOSIZE)
            dock_->move_dragged_window_sync(tile->id, overlay_->tile_rect_screen_px(*tile));
            // 2. Immediately sync TileChrome border to the window's ACTUAL live screen pixels
            sync_tile_chrome();
            bool any_p = false, p = false;
            if (chrome_) { chrome_->render_if_needed(false, &p, false); any_p |= p; }
            if (just_detached && overlay_) {
                overlay_->invalidate();
                overlay_->render_if_needed(false, &p, false);
                any_p |= p;
            }
            if (any_p) gpu_.commit_dcomp();
        } else {
            // Widget tile (or unbound window placeholder)
            sync_widget_windows(true);
            sync_tile_chrome();
            bool any_p = false, p = false;
            if (chrome_) { chrome_->render_if_needed(false, &p, false); any_p |= p; }
            if (auto it = widget_windows_.find(tile->id); it != widget_windows_.end() && it->second) {
                it->second->render_if_needed(false, &p, false);
                any_p |= p;
            }
            if ((just_detached || tile->kind == TileKind::Window) && overlay_) {
                overlay_->invalidate();
                overlay_->render_if_needed(false, &p, false);
                any_p |= p;
            }
            if (any_p) gpu_.commit_dcomp();
        }
    } else {
        sync_tile_chrome();
        if (chrome_) chrome_->render_if_needed();
    }
}

void AppController::on_space_drag_end() {
    if (drag_move_pending_) {
        process_pending_drag_move();
    }
    drag_move_pending_ = false;
    drag_move_posted_ = false;
    bool moved = drag_moved_;
    std::string tid = drag_tile_id_;
    drag_tile_id_.clear();
    drag_moved_ = false;
    overlay_->set_drag_tile("", false);
    if (moved) {
        if (auto* tile = cfg_.active_board().find_tile(tid)) {
            if (!cfg_.sync_window_during_drag) {
                detach_grid_tile(*tile, false);
                tile->free_x = std::round(drag_preview_x_);
                tile->free_y = std::round(drag_preview_y_);
            } else {
                tile->free_x = std::round(tile->free_x);
                tile->free_y = std::round(tile->free_y);
                if (tile->custom_width) tile->custom_width = std::round(*tile->custom_width);
                if (tile->custom_height) tile->custom_height = std::round(*tile->custom_height);
            }
        }
        config_store_.save_async(cfg_);
        sync_all_windows(true, false);
    } else {
        sync_tile_chrome();
        raise_top_chrome();
    }
}

void AppController::on_resize_start(const std::string& tile_id, uint32_t edges) {
    auto* tile = cfg_.active_board().find_tile(tile_id);
    if (!tile) return;
    if (context_menu_) context_menu_->close_menu();
    if (bubble_) bubble_->close_bubble();
    if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();

    tile->z_index = ++z_counter_;
    auto ws = overlay_->workspace_rect_dip();
    auto r = overlay_->compute_tile_rect_dip(*tile);

    resize_tile_id_ = tile_id;
    resize_start_x_ = tile->is_free_positioned ? tile->free_x : std::round(r.x - ws.x);
    resize_start_y_ = tile->is_free_positioned ? tile->free_y : std::round(r.y - ws.y);
    resize_start_w_ = std::max<double>(120.0, std::round(r.w));
    resize_start_h_ = std::max<double>(90.0, std::round(r.h));

    if ((edges & (EDGE_LEFT | EDGE_TOP)) && !tile->is_free_positioned) {
        detach_grid_tile(*tile);
    } else {
        if (!tile->custom_width) tile->custom_width = resize_start_w_;
        if (!tile->custom_height) tile->custom_height = resize_start_h_;
    }
    raise_top_chrome();
}

void AppController::on_resize_delta(const std::string& tile_id, uint32_t edges, int dx_px, int dy_px) {
    if (resize_tile_id_ != tile_id) return;
    auto* tile = cfg_.active_board().find_tile(tile_id);
    if (!tile) return;

    constexpr double min_w = 120.0, min_h = 90.0;
    float s = monitors_.get(cfg_.monitor_index).dpi_scale;
    double dx = dx_px / s;
    double dy = dy_px / s;

    auto ws = overlay_->workspace_rect_dip();
    bool anchored = cfg_.active_board().is_tile_anchored(*tile);
    double bw = std::max(320.0, static_cast<double>(ws.w));
    double bh = std::max(220.0, static_cast<double>(ws.h));
    double max_w = anchored ? bw : bw * 1.5;
    double max_h = anchored ? bh : bh * 1.5;

    double pw = tile->custom_width.value_or(resize_start_w_);
    double ph = tile->custom_height.value_or(resize_start_h_);
    double pl = tile->free_x;
    double pt = tile->free_y;

    if (edges & EDGE_RIGHT) {
        double lim = anchored && tile->is_free_positioned ? std::max(min_w, bw - resize_start_x_) : max_w;
        pw = std::clamp(resize_start_w_ + dx, min_w, lim);
    } else if (edges & EDGE_LEFT) {
        double re = resize_start_x_ + resize_start_w_;
        double min_l = anchored ? 0.0 : -(max_w - 60.0);
        pl = std::clamp(resize_start_x_ + dx, min_l, re - min_w);
        pw = std::clamp(re - pl, min_w, max_w);
    }

    if (edges & EDGE_BOTTOM) {
        double lim = anchored && tile->is_free_positioned ? std::max(min_h, bh - resize_start_y_) : max_h;
        ph = std::clamp(resize_start_h_ + dy, min_h, lim);
    } else if (edges & EDGE_TOP) {
        double be = resize_start_y_ + resize_start_h_;
        double min_t = anchored ? 0.0 : -(max_h - 40.0);
        pt = std::clamp(resize_start_y_ + dy, min_t, be - min_h);
        ph = std::clamp(be - pt, min_h, max_h);
    }

    if (hooks_.has_subscribers(OVERGRID_HOOK_TILE_RESIZING)) {
        OvergridTileResizeCtx ctx{
            build_tile_snapshot(*tile), pw, ph,
            (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 ? 1 : 0, 0
        };
        hooks_.invoke(OVERGRID_HOOK_TILE_RESIZING, &ctx);
        if (ctx.cancel) return;
        pw = std::clamp(ctx.proposed_width, min_w, max_w);
        ph = std::clamp(ctx.proposed_height, min_h, max_h);
    }

    tile->custom_width = std::round(pw);
    tile->custom_height = std::round(ph);
    if (edges & EDGE_LEFT) tile->free_x = std::round(pl);
    if (edges & EDGE_TOP) tile->free_y = std::round(pt);

    if (tile->kind == TileKind::NotesWidget) overlay_->sync_notes_editors();
    sync_all_windows(false, true);
}

void AppController::on_resize_end() {
    resize_tile_id_.clear();
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    sync_all_windows(true, false);
}

void AppController::update_animation_timer_state() {
    if (!overlay_ || !overlay_->hwnd()) return;
    bool any_widget_anim = false;
    for (const auto& [_, w] : widget_windows_) {
        if (w && w->is_animating()) { any_widget_anim = true; break; }
    }
    bool need_anim = overlay_->is_animating()
                  || any_widget_anim
                  || (dock_bar_ && dock_bar_->is_animating())
                  || (chrome_ && chrome_->is_animating())
                  || (toast_ && toast_->is_animating())
                  || (bubble_ && bubble_->is_animating())
                  || (picker_ && picker_->is_animating())
                  || (plugin_mgr_ui_ && plugin_mgr_ui_->is_animating())
                  || (board_name_ui_ && board_name_ui_->is_animating())
                  || (context_menu_ && context_menu_->is_animating());

    if (need_anim && !anim_timer_running_) {
        // 8ms interval (~125Hz silky-smooth animations; shuts off completely to 0% CPU when idle!)
        SetTimer(overlay_->hwnd(), kAnimTimerId, 8, nullptr);
        anim_timer_running_ = true;
    } else if (!need_anim && anim_timer_running_) {
        KillTimer(overlay_->hwnd(), kAnimTimerId);
        anim_timer_running_ = false;
    }

    bool has_periodic_plugin_on_board = false;
    if (plugins_ && !plugins_->widgets().empty()) {
        const auto& board = cfg_.active_board();
        for (const auto& t : board.tiles) {
            if (t.kind == TileKind::PluginWidget) {
                if (const auto* pw = plugins_->find_widget(t.plugin_widget_type_id); pw && pw->refresh_interval_ms > 0) {
                    has_periodic_plugin_on_board = true;
                    break;
                }
            }
        }
    }

    bool need_widget_tick = widgets_->has_running_timers() || has_periodic_plugin_on_board;
    if (need_widget_tick && !widget_timer_running_) {
        SetTimer(overlay_->hwnd(), kWidgetTickTimerId, 200, nullptr);
        widget_timer_running_ = true;
    } else if (!need_widget_tick && widget_timer_running_) {
        KillTimer(overlay_->hwnd(), kWidgetTickTimerId);
        widget_timer_running_ = false;
    }

    // Dynamic watchdog timer: completely OFF when no windows are docked (true 0% idle CPU!),
    // 450ms when overlay is open, 2500ms when hidden in HUD mode.
    UINT target_watchdog = 0;
    if (dock_ && dock_->has_docked_windows()) {
        target_watchdog = is_open_ ? 450u : 2500u;
    }
    if (target_watchdog != watchdog_interval_ms_) {
        if (target_watchdog == 0) {
            KillTimer(overlay_->hwnd(), kSafetyAliveTimerId);
        } else {
            SetTimer(overlay_->hwnd(), kSafetyAliveTimerId, target_watchdog, nullptr);
        }
        watchdog_interval_ms_ = target_watchdog;
    }
}

void AppController::render_dirty_windows() {
    bool any_presented = false;
    bool presented = false;
    auto render_one = [&](DCompWindow* w) {
        if (w) {
            w->render_if_needed(false, &presented, false);
            any_presented |= presented;
        }
    };
    render_one(overlay_.get());
    for (auto& [_, w] : widget_windows_) {
        render_one(w.get());
    }
    render_one(chrome_.get());
    render_one(dock_bar_.get());
    render_one(toast_.get());
    render_one(bubble_.get());
    render_one(picker_.get());
    render_one(plugin_mgr_ui_.get());
    render_one(board_name_ui_.get());
    render_one(context_menu_.get());

    if (any_presented) {
        gpu_.commit_dcomp();
    }
}

void AppController::tick_animations(double now) {
    last_anim_tick_sec_ = now;
    if (overlay_) overlay_->tick_animation(now);
    for (auto& [_, w] : widget_windows_) {
        if (w && w->is_animating()) w->tick_animation();
    }
    if (dock_bar_) dock_bar_->tick(now);
    if (chrome_) chrome_->tick(now);
    if (toast_) toast_->tick(now);
    if (bubble_) bubble_->tick(now);
    if (picker_) picker_->tick(now);
    if (plugin_mgr_ui_) plugin_mgr_ui_->tick(now);
    if (board_name_ui_) board_name_ui_->tick(now);
    if (context_menu_) context_menu_->tick(now);
    update_animation_timer_state();
}

int AppController::run_message_loop() {
    render_dirty_windows();
    MSG msg{};
    while (true) {
        // Wait for Win32 messages OR second-instance activation event (0% CPU when idle!).
        // While animating, bound wait to 8ms so WinEvent traffic can never starve WM_TIMER.
        DWORD wait_ms = anim_timer_running_ ? 8u : INFINITE;
        DWORD wait_res = activate_event_
            ? MsgWaitForMultipleObjects(1, &activate_event_, FALSE, wait_ms, QS_ALLINPUT)
            : MsgWaitForMultipleObjects(0, nullptr, FALSE, wait_ms, QS_ALLINPUT);

        if (activate_event_ && wait_res == WAIT_OBJECT_0) {
            set_overlay_open(true);
            show_notification("Overgrid уже запущен", "Активирован текущий экземпляр приложения", "ℹ");
        }

        // Cap per-iteration drain so high-frequency WinEvents from docked browsers/games
        // can never starve animation ticking or DirectComposition frame presentation.
        int msg_budget = 64;
        while (msg_budget-- > 0 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                shutdown_cleanly();
                return static_cast<int>(msg.wParam);
            }
            if (msg.message == WM_TIMER && msg.hwnd == overlay_->hwnd()) {
                if (msg.wParam == kAnimTimerId) {
                    tick_animations(now_seconds());
                } else if (msg.wParam == kWidgetTickTimerId) {
                    double now = now_seconds();
                    if (widgets_->tick_timers(cfg_.active_board())) invalidate_widget_windows();
                    if (plugins_->needs_widget_redraw(now)) invalidate_widget_windows();
                    update_animation_timer_state();
                } else if (msg.wParam == kSafetyAliveTimerId) {
                    dock_->check_alive_windows();
                    if (is_open_ && drag_tile_id_.empty() && resize_tile_id_.empty()) {
                        dock_->enforce_all_bounds();
                    }
                } else if (msg.wParam == kInteractiveFlushTimerId) {
                    KillTimer(overlay_->hwnd(), kInteractiveFlushTimerId);
                    interactive_flush_armed_ = false;
                    if (pending_interactive_sync_) {
                        sync_all_windows(true, true);
                    }
                } else if (msg.wParam == kDockSettleTimerId) {
                    KillTimer(overlay_->hwnd(), kDockSettleTimerId);
                    if (is_open_ && resize_tile_id_.empty() && drag_tile_id_.empty()) {
                        dock_->settle_bounds();
                        raise_top_chrome();
                    }
                } else if (msg.wParam == kAutoUpdateTimerId) {
                    KillTimer(overlay_->hwnd(), kAutoUpdateTimerId);
                    if (cfg_.auto_update) {
                        trigger_update_check(false);
                    }
                } else if (msg.wParam == kUpdateApplyTimerId) {
                    KillTimer(overlay_->hwnd(), kUpdateApplyTimerId);
                    apply_pending_update_and_restart();
                } else if (msg.wParam == kPluginAutoUpdateTimerId) {
                    // Check immediately on first fire (4s after startup), then every 6 hours (0% idle CPU)
                    SetTimer(overlay_->hwnd(), kPluginAutoUpdateTimerId, 6u * 60u * 60u * 1000u, nullptr);
                    if (cfg_.plugins.auto_update_plugins) {
                        trigger_plugin_update_check(false);
                    }
                } else if (msg.wParam == kPostSubmitRefreshTimerId) {
                    KillTimer(overlay_->hwnd(), kPostSubmitRefreshTimerId);
                    if (plugin_store_) {
                        plugin_store_->refresh_catalog_async(cfg_.plugins.registry_urls, true);
                    }
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (anim_timer_running_) {
            double now = now_seconds();
            if ((now - last_anim_tick_sec_) >= 0.007) {
                tick_animations(now);
            }
        }

        render_dirty_windows();
        update_animation_timer_state();
    }
}

void AppController::shutdown_cleanly(bool from_crash) {
    if (shutting_down_) return;
    shutting_down_ = true;

    if (overlay_ && overlay_->hwnd()) {
        KillTimer(overlay_->hwnd(), kAnimTimerId);
        KillTimer(overlay_->hwnd(), kWidgetTickTimerId);
        KillTimer(overlay_->hwnd(), kSafetyAliveTimerId);
        KillTimer(overlay_->hwnd(), kDockSettleTimerId);
        KillTimer(overlay_->hwnd(), kInteractiveFlushTimerId);
        KillTimer(overlay_->hwnd(), kAutoUpdateTimerId);
        KillTimer(overlay_->hwnd(), kUpdateApplyTimerId);
        KillTimer(overlay_->hwnd(), kPluginAutoUpdateTimerId);
        KillTimer(overlay_->hwnd(), kPostSubmitRefreshTimerId);
    }
    unregister_hotkeys();
    unregister_all_plugin_hotkeys();
    remove_tray_icon();

    if (!from_crash) {
        if (updater_) updater_->stop();
        updater_.reset();
        if (plugin_store_) plugin_store_->stop();
        plugin_store_.reset();
    }

    audio_.shutdown();

    if (input_hook_) input_hook_->set_active(false);
    if (dock_) dock_->undock_all();

    if (!from_crash) {
        plugins_.reset();
        config_store_.save_now(cfg_);
        crash_guard::mark_session_clean_exit();
    }

    context_menu_.reset();
    board_name_ui_.reset();
    plugin_mgr_ui_.reset();
    picker_.reset();
    bubble_.reset();
    toast_.reset();
    dock_bar_.reset();
    chrome_.reset();
    widget_windows_.clear();
    {
        std::lock_guard lock(plugin_popups_mu_);
        plugin_popups_.clear();
    }
    destroy_popup_owner_window();
    overlay_.reset();
}

} // namespace overgrid
