#include "app.hpp"
#include "dock/window_enumerator.hpp"
#include <algorithm>
#include <cmath>

namespace overgrid {

namespace {
enum TrayCmd : UINT {
    CMD_TOGGLE = 3001,
    CMD_PLUGINS = 3002,
    CMD_BRING_IN = 3003,
    CMD_RESET_GRID = 3004,
    CMD_EXIT = 3005,
    CMD_PLUGIN_BASE = 3100
};
} // namespace

AppController::AppController(HINSTANCE hinst, bool safe_mode, HANDLE activate_event)
    : hinst_(hinst), safe_mode_(safe_mode), activate_event_(activate_event) {}

AppController::~AppController() {
    shutdown_cleanly();
}

bool AppController::initialize() {
    if (!gpu_.initialize()) {
        MessageBoxW(nullptr, L"Не удалось инициализировать Direct3D 11 / DirectComposition.", L"Overgrid", MB_ICONERROR);
        return false;
    }

    cfg_ = config_store_.load();
    monitors_.refresh();

    plugins_ = std::make_unique<PluginManager>(safe_mode_, theme_, hooks_, PluginManager::HostCallbacks{
        .show_notification = [this](const std::string& t, const std::string& m, const std::string& ic) {
            show_notification(t, m, ic);
        },
        .on_ui_refresh = [this] {
            if (overlay_) overlay_->invalidate();
            if (chrome_) chrome_->invalidate();
            if (dock_bar_) dock_bar_->update_placement(is_open_);
            if (toast_) toast_->invalidate();
            update_animation_timer_state();
        },
        .on_state_changed = [this] {
            cfg_.plugins.enabled_ids = plugins_->enabled_ids();
            cfg_.plugins.priority_order = plugins_->priority_order();
            config_store_.save_async(cfg_);
        }
    });

    widgets_ = std::make_unique<BuiltinWidgets>(audio_, BuiltinWidgets::Callbacks{
        .on_save_requested = [this] { config_store_.save_async(cfg_); },
        .on_notify = [this](const std::string& t, const std::string& m) { show_notification(t, m, "⏱"); },
        .on_redraw = [this] {
            if (overlay_) overlay_->invalidate();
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
            if (auto* t = cfg_.active_board().find_tile(tile_id)) {
                t->z_index = ++z_counter_;
            }
            POINT pt{};
            if (dock_bar_ && dock_bar_->is_drawer_open() && GetCursorPos(&pt) && !dock_bar_->contains_screen_point(pt.x, pt.y)) {
                dock_bar_->close_drawer();
            }
            sync_tile_chrome();
            raise_top_chrome();
        },
        .on_scaled_changed = [this](const std::string&, bool) {
            if (overlay_) overlay_->invalidate();
        },
        .get_tile_snapshot = [this](const std::string& id) {
            return build_tile_snapshot_by_id(id);
        }
    });
    dock_->set_active_board(cfg_.active_board().id);

    input_hook_ = std::make_unique<GlobalInputHook>(GlobalInputHook::Callbacks{
        .can_intercept_space = [this]() {
            if (!is_open_ || shutting_down_) return false;
            if (dock_bar_ && dock_bar_->is_recording_hotkey()) return false;
            if (picker_ && picker_->is_visible()) return false;
            if (plugin_mgr_ui_ && plugin_mgr_ui_->is_visible()) return false;
            if (board_name_ui_ && board_name_ui_->is_visible()) return false;
            return true;
        },
        .try_start_drag = [this](int sx, int sy) { return on_space_drag_start(sx, sy); },
        .on_drag_move = [this](int sx, int sy) { on_space_drag_move(sx, sy); },
        .on_drag_end = [this] { on_space_drag_end(); },
        .on_mouse_move = [this](int sx, int sy) {
            if (dock_bar_) dock_bar_->on_global_mouse_move(sx, sy);
            if (chrome_) chrome_->on_global_mouse_move(sx, sy);
            if (overlay_) overlay_->on_global_mouse_move(sx, sy);
        },
        .on_alt_changed = [this](bool alt_down) {
            if (chrome_) chrome_->set_alt_held(alt_down);
        }
    });

    overlay_ = std::make_unique<OverlayWindow>(gpu_, cfg_, theme_, *plugins_, *widgets_, OverlayWindow::Callbacks{
        .on_empty_cell_click = [this](int r, int c) { open_picker_for_cell(r, c); },
        .on_board_double_click = [this](float fx, float fy) { open_picker_for_free(PointF{ fx, fy }); },
        .on_backdrop_click = [this] {
            if (bubble_) bubble_->close_bubble(true);
            if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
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
        },
        .on_tray_event = [this](UINT ev) {
            if (ev == WM_LBUTTONDBLCLK) toggle_overlay();
            else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) show_tray_menu();
        },
        .on_audio_changed = [this] {
            if (overlay_) overlay_->invalidate();
        },
        .on_key_down = [this](WPARAM vk) {
            if (vk == VK_ESCAPE) {
                if (bubble_ && bubble_->is_visible()) bubble_->close_bubble();
                else if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
            }
        },
        .on_session_ending = [this] { shutdown_cleanly(); }
    });

    chrome_ = std::make_unique<TileChromeWindow>(gpu_, theme_, TileChromeWindow::Callbacks{
        .on_gear_click = [this](const std::string& tid, POINT anchor_px) {
            if (!bubble_) return;
            auto& board = cfg_.active_board();
            auto* tile = board.find_tile(tid);
            if (!tile) return;
            RectF tr = overlay_->compute_tile_rect_dip(*tile);
            bubble_->open_for_tile(board, *tile, tr.w, tr.h, cfg_.hidden_opacity, monitors_.get(cfg_.monitor_index), anchor_px, {
                .on_changed = [this] {
                    config_store_.save_async(cfg_);
                    if (dock_bar_) dock_bar_->invalidate();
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
            dock_bar_->invalidate();
        },
        .on_tile_visibility_changed = [this](const std::string& tid, bool vis, std::optional<int> op) {
            if (auto* t = cfg_.active_board().find_tile(tid)) {
                t->visible_when_hidden = vis;
                t->hidden_opacity_override = op;
                config_store_.save_async(cfg_);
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
        .on_notification_mode_changed = [this](NotificationDisplayMode mode) {
            cfg_.notification_mode = mode;
            config_store_.save_async(cfg_);
            show_notification("Режим оповещений",
                              mode == NotificationDisplayMode::Always ? "Оповещения отображаются всегда" : "Только при открытом оверлее", "🔔");
        },
        .on_test_notification = [this] {
            show_notification("Тестовое оповещение", "DirectComposition GPU уведомления активны (0% CPU в простое).", "🔔");
        },
        .on_open_plugin_manager = [this] {
            dock_bar_->close_drawer();
            plugin_mgr_ui_->open(monitors_.get(cfg_.monitor_index),
                [this](const std::string& t, const std::string& m) { show_notification(t, m, "🧩"); },
                [this] { raise_top_chrome(); });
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
            } else if (target == HotkeyRecordTarget::CaptureWindow) {
                cfg_.capture_hotkey_modifiers = mods;
                cfg_.capture_hotkey_vk = vk;
                cfg_.capture_hotkey_display = disp;
            }
            register_hotkeys();
            config_store_.save_async(cfg_);
            show_notification("Горячая клавиша обновлена", disp, "⌨");
        },
        .on_visibility_changed = [this](bool visible) {
            if (hooks_.has_subscribers(OVERGRID_HOOK_DOCKBAR_VISIBILITY)) {
                OvergridDockBarVisCtx ctx{ visible ? 1 : 0, static_cast<OvergridDockEdge>(cfg_.dock_bar_edge), 0 };
                hooks_.invoke(OVERGRID_HOOK_DOCKBAR_VISIBILITY, &ctx);
            }
            if (overlay_) overlay_->invalidate();
            raise_top_chrome();
        }
    });

    toast_ = std::make_unique<ToastWindow>(gpu_, theme_);
    bubble_ = std::make_unique<TileBubblePopup>(gpu_, theme_, *plugins_);
    picker_ = std::make_unique<TilePickerPopup>(gpu_, theme_, *plugins_);
    plugin_mgr_ui_ = std::make_unique<PluginManagerPopup>(gpu_, theme_, *plugins_);
    board_name_ui_ = std::make_unique<BoardNamePopup>(gpu_, theme_);

    if (!overlay_->create(hinst_) || !chrome_->create(hinst_) || !dock_bar_->create(hinst_) ||
        !toast_->create(hinst_) || !bubble_->create(hinst_) || !picker_->create(hinst_) ||
        !plugin_mgr_ui_->create(hinst_) || !board_name_ui_->create(hinst_)) {
        return false;
    }

    audio_.initialize(overlay_->hwnd(), OverlayWindow::kMsgAudioChanged);
    setup_tray_icon();
    register_hotkeys();

    plugins_->discover_and_restore(cfg_.plugins.enabled_ids, cfg_.plugins.priority_order);

    apply_monitor_bounds();
    set_overlay_open(true, true);

    // Lightweight 1.5s dead-window check only (0% overhead when no windows docked)
    SetTimer(overlay_->hwnd(), kSafetyAliveTimerId, 1500, nullptr);

    show_notification("Overgrid v3.0.1 Native готов", "DirectComposition GPU • Клавиша: " + cfg_.hotkey_display, "✦");
    return true;
}

void AppController::setup_tray_icon() {
    tray_nid_.cbSize = sizeof(tray_nid_);
    tray_nid_.hWnd = overlay_->hwnd();
    tray_nid_.uID = 1;
    tray_nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray_nid_.uCallbackMessage = OverlayWindow::kMsgTray;
    tray_nid_.hIcon = LoadIconW(hinst_, MAKEINTRESOURCEW(101));
    if (!tray_nid_.hIcon) tray_nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(tray_nid_.szTip, L"Overgrid v3.0.1 Native");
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
    DestroyMenu(menu);

    if (cmd == CMD_TOGGLE) toggle_overlay();
    else if (cmd == CMD_PLUGINS) {
        if (!is_open_) set_overlay_open(true);
        plugin_mgr_ui_->open(monitors_.get(cfg_.monitor_index),
            [this](const std::string& t, const std::string& m) { show_notification(t, m, "🧩"); },
            [this] { raise_top_chrome(); });
    } else if (cmd == CMD_BRING_IN) bring_all_tiles_in_screen();
    else if (cmd == CMD_RESET_GRID) reset_grid_weights();
    else if (cmd == CMD_EXIT) PostQuitMessage(0);
    else if (cmd >= CMD_PLUGIN_BASE) {
        size_t idx = cmd - CMD_PLUGIN_BASE;
        if (idx < pitems.size() && pitems[idx].on_click) {
            pitems[idx].on_click(pitems[idx].user_data);
        }
    }
}

void AppController::register_hotkeys() {
    if (!overlay_ || !overlay_->hwnd()) return;
    unregister_hotkeys();
    bool ok1 = RegisterHotKey(overlay_->hwnd(), kHotkeyToggle, cfg_.hotkey_modifiers | MOD_NOREPEAT, cfg_.hotkey_vk) != FALSE;
    bool ok2 = RegisterHotKey(overlay_->hwnd(), kHotkeyCapture, cfg_.capture_hotkey_modifiers | MOD_NOREPEAT, cfg_.capture_hotkey_vk) != FALSE;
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

void AppController::set_overlay_open(bool open, bool immediate) {
    if (hooks_.has_subscribers(OVERGRID_HOOK_OVERLAY_TOGGLING)) {
        OvergridOverlayToggleCtx ctx{ open ? 1 : 0, cfg_.hidden_opacity, 0 };
        hooks_.invoke(OVERGRID_HOOK_OVERLAY_TOGGLING, &ctx);
        if (ctx.cancel) return;
        cfg_.hidden_opacity = std::clamp(ctx.hidden_opacity, 0, 100);
    }

    is_open_ = open;
    input_hook_->set_active(open);
    if (!open) {
        if (bubble_) bubble_->close_bubble(true);
        if (picker_) picker_->close_picker(true);
        if (plugin_mgr_ui_) plugin_mgr_ui_->close_dialog();
        if (board_name_ui_) board_name_ui_->close_dialog(true);
    }

    overlay_->set_overlay_open(open, immediate);
    dock_bar_->update_placement(open);
    if (open) chrome_->show(false);
    else chrome_->hide();

    sync_all_windows(true);
    update_animation_timer_state();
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
    add_tile_from_picker(res, cell, std::nullopt);
    show_notification("Окно добавлено в оверлей", info->title, "⊞");
}

void AppController::show_notification(const std::string& title, const std::string& msg, const std::string& icon) {
    if (shutting_down_ || !toast_) return;
    if (cfg_.notification_mode == NotificationDisplayMode::OverlayOnly && !is_open_) return;
    toast_->position_on_monitor(monitors_.get(cfg_.monitor_index));
    toast_->show_toast(title, msg, icon);
    update_animation_timer_state();
}

void AppController::apply_monitor_bounds() {
    auto mon = monitors_.get(cfg_.monitor_index);
    overlay_->position_on_monitor(mon);
    chrome_->position_on_monitor(mon);
    dock_bar_->update_placement(is_open_);
    toast_->position_on_monitor(mon);
    sync_tile_chrome();
}

void AppController::sync_tile_chrome() {
    if (!chrome_ || !overlay_) return;
    const auto& board = cfg_.active_board();
    auto ws = overlay_->workspace_rect_dip();
    auto geom = overlay_->current_grid_geometry();
    std::vector<TileChromeItem> items;
    items.reserve(board.tiles.size());
    for (const auto& t : board.tiles) {
        RectF r = grid_layout::compute_tile_rect(board, geom, t, ws);
        items.push_back({ t.id, r, t.z_index, !drag_tile_id_.empty() && drag_tile_id_ == t.id });
    }
    chrome_->set_items(std::move(items));
}

void AppController::schedule_dock_settle(UINT delay_ms) {
    if (!overlay_ || !overlay_->hwnd() || shutting_down_) return;
    SetTimer(overlay_->hwnd(), kDockSettleTimerId, delay_ms, nullptr);
}

void AppController::sync_all_windows(bool force, bool interactive) {
    if (shutting_down_) return;

    if (interactive) {
        // Always update GPU chrome & overlay immediately so cell border tracks cursor at 0ms lag!
        sync_tile_chrome();
        overlay_->invalidate();

        double now = now_seconds();
        if (!force && (now - last_interactive_sync_sec_) < 0.014) {
            pending_interactive_sync_ = true;
            if (!interactive_flush_armed_ && overlay_ && overlay_->hwnd()) {
                SetTimer(overlay_->hwnd(), kInteractiveFlushTimerId, 16, nullptr);
                interactive_flush_armed_ = true;
            }
            return;
        }
        last_interactive_sync_sec_ = now;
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
    }

    const auto& board = cfg_.active_board();

    std::unordered_map<std::string, RECT> rects;
    std::unordered_map<std::string, int> opacities;
    std::unordered_map<std::string, bool> vis_hidden;

    for (const auto& t : board.tiles) {
        vis_hidden[t.id] = t.visible_when_hidden;
        opacities[t.id] = t.effective_hidden_opacity(cfg_.hidden_opacity);
        if (t.kind == TileKind::Window && t.window_handle) {
            rects[t.id] = overlay_->tile_rect_screen_px(t);
        }
    }

    dock_->set_top_barrier_hwnd(is_open_ && chrome_->is_visible() ? chrome_->hwnd() : nullptr);
    dock_->sync_all(is_open_, cfg_.hidden_opacity, rects, opacities, vis_hidden, force, interactive);
    if (!interactive) {
        sync_tile_chrome();
        if (is_open_) raise_top_chrome();
        overlay_->invalidate();
        if (force && is_open_ && !rects.empty()) {
            schedule_dock_settle(110);
        }
    }
}

void AppController::raise_top_chrome() {
    if (!is_open_ || shutting_down_) return;

    // Clean top-down Z-order barrier: Toast -> Modal -> DockBar -> EdgeTrigger -> Bubble -> Unified TileChrome -> Docked Windows -> Overlay
    HWND prev = HWND_TOPMOST;
    auto place = [&](HWND h) {
        if (!h || !IsWindowVisible(h)) return;
        if (prev != HWND_TOPMOST) {
            if ((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
                SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            if (GetWindow(h, GW_HWNDPREV) == prev) {
                prev = h;
                return;
            }
        }
        SetWindowPos(h, prev, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        prev = h;
    };

    if (toast_) place(toast_->hwnd());
    if (picker_ && picker_->is_visible()) place(picker_->hwnd());
    if (plugin_mgr_ui_ && plugin_mgr_ui_->is_visible()) place(plugin_mgr_ui_->hwnd());
    if (board_name_ui_ && board_name_ui_->is_visible()) place(board_name_ui_->hwnd());
    if (dock_bar_ && dock_bar_->is_visible()) place(dock_bar_->hwnd());
    if (dock_bar_ && dock_bar_->edge_trigger_hwnd()) place(dock_bar_->edge_trigger_hwnd());
    if (overlay_ && dock_bar_) {
        overlay_->set_edge_indicator_visible(cfg_.dock_bar_auto_hide && !dock_bar_->is_auto_revealed());
    }
    if (bubble_ && bubble_->is_visible()) place(bubble_->hwnd());
    if (chrome_ && chrome_->is_visible()) place(chrome_->hwnd());

    // Place docked windows directly below TileChrome in descending Z-order
    const auto& board = cfg_.active_board();
    std::vector<const TileItem*> ordered;
    for (const auto& t : board.tiles) {
        if (t.kind == TileKind::Window && t.window_handle) ordered.push_back(&t);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const TileItem* a, const TileItem* b) {
        return a->z_index > b->z_index;
    });
    for (const auto* t : ordered) {
        if (HWND dh = dock_->get_active_docked_handle(t->id)) place(dh);
    }
    if (overlay_ && overlay_->is_visible()) place(overlay_->hwnd());
}

void AppController::open_picker_for_cell(int row, int col) {
    picker_->open(monitors_.get(cfg_.monitor_index), dock_->get_docked_handles(), false, "",
                  [this, row, col](std::optional<TilePickerPopup::Result> res) {
        if (res) add_tile_from_picker(*res, std::make_pair(row, col), std::nullopt);
        raise_top_chrome();
    });
}

void AppController::open_picker_for_free(std::optional<PointF> pos_dip) {
    picker_->open(monitors_.get(cfg_.monitor_index), dock_->get_docked_handles(), false, "",
                  [this, pos_dip](std::optional<TilePickerPopup::Result> res) {
        if (res) {
            auto& b = cfg_.active_board();
            std::optional<std::pair<int, int>> cell;
            if (!pos_dip && !b.is_board_mode) cell = grid_layout::find_first_free_cell(b);
            add_tile_from_picker(*res, cell, pos_dip);
        }
        raise_top_chrome();
    });
}

void AppController::open_rebind_picker(const std::string& tile_id) {
    std::string hint;
    if (auto* t = cfg_.active_board().find_tile(tile_id)) hint = t->last_process_name;
    picker_->open(monitors_.get(cfg_.monitor_index), dock_->get_docked_handles(), true, hint,
                  [this, tile_id](std::optional<TilePickerPopup::Result> res) {
        if (res && res->window) {
            if (auto* t = cfg_.active_board().find_tile(tile_id)) {
                if (dock_->dock_window(cfg_.active_board().id, t->id, res->window->handle, res->window->process_name, res->window->title)) {
                    t->window_handle = res->window->handle;
                    t->title = res->window->title;
                    t->last_process_name = res->window->process_name;
                    t->last_window_title_hint = res->window->title;
                    config_store_.save_async(cfg_);
                    sync_all_windows(true);
                }
            }
        }
        raise_top_chrome();
    });
}

void AppController::add_tile_from_picker(const TilePickerPopup::Result& res,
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
            return;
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

    board.tiles.push_back(std::move(tile));
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    sync_all_windows(true);
    update_animation_timer_state();
}

void AppController::remove_tile(const std::string& tile_id) {
    if (bubble_) bubble_->close_bubble();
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
    if (bubble_) bubble_->close_bubble();
    cfg_.active_board_id = board_id;
    cfg_.ensure_valid();
    dock_->set_active_board(cfg_.active_board_id);
    config_store_.save_async(cfg_);
    overlay_->sync_notes_editors();
    dock_bar_->update_placement(is_open_);
    sync_all_windows(true);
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

void AppController::detach_grid_tile(TileItem& tile) {
    if (tile.is_free_positioned) return;
    auto ws = overlay_->workspace_rect_dip();
    auto r = overlay_->compute_tile_rect_dip(tile);
    tile.is_free_positioned = true;
    tile.free_x = std::round(r.x - ws.x);
    tile.free_y = std::round(r.y - ws.y);
    tile.custom_width = std::max<double>(140.0, std::round(r.w));
    tile.custom_height = std::max<double>(110.0, std::round(r.h));
    tile.z_index = ++z_counter_;
}

void AppController::clamp_free_position(const TileItem& tile, double raw_x, double raw_y, double w, double h,
                                        double& out_x, double& out_y) {
    RectF ws = overlay_->workspace_rect_dip();
    double bw = std::max(300.0, static_cast<double>(ws.w));
    double bh = std::max(200.0, static_cast<double>(ws.h));
    if (cfg_.active_board().is_tile_anchored(tile)) {
        out_x = std::round(std::clamp(raw_x, 0.0, std::max(0.0, bw - w)));
        out_y = std::round(std::clamp(raw_y, 0.0, std::max(0.0, bh - h)));
    } else {
        out_x = std::round(std::clamp(raw_x, -(w - 44.0), bw - 44.0));
        out_y = std::round(std::clamp(raw_y, -(h - 32.0), bh - 28.0));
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
    if (!is_open_ || shutting_down_) return false;
    if (dock_bar_->is_recording_hotkey() || dock_bar_->contains_screen_point(sx, sy)) return false;
    if (bubble_->contains_screen_point(sx, sy)) return false;
    if (picker_->is_visible() || plugin_mgr_ui_->is_visible() || board_name_ui_->is_visible()) return false;

    auto mon = monitors_.get(cfg_.monitor_index);
    float dx = static_cast<float>(sx - mon.bounds.left) / mon.dpi_scale;
    float dy = static_cast<float>(sy - mon.bounds.top) / mon.dpi_scale;

    auto& board = cfg_.active_board();
    auto ws = overlay_->workspace_rect_dip();
    auto geom = overlay_->current_grid_geometry();

    // Hit-test tiles front-most first
    std::vector<TileItem*> cands;
    for (auto& t : board.tiles) cands.push_back(&t);
    std::stable_sort(cands.begin(), cands.end(), [](const TileItem* a, const TileItem* b) {
        if (a->is_free_positioned != b->is_free_positioned) return a->is_free_positioned;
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
            drag_moved_ = false;
            t->z_index = ++z_counter_;
            if (bubble_) bubble_->close_bubble(true);
            if (dock_bar_ && dock_bar_->is_drawer_open()) dock_bar_->close_drawer();
            overlay_->set_drag_tile(drag_tile_id_);
            sync_tile_chrome();
            raise_top_chrome();
            return true;
        }
    }
    return false;
}

void AppController::on_space_drag_move(int sx, int sy) {
    if (drag_tile_id_.empty()) return;
    auto* tile = cfg_.active_board().find_tile(drag_tile_id_);
    if (!tile) return;

    int dx_px = sx - drag_start_mx_;
    int dy_px = sy - drag_start_my_;
    if (!drag_moved_) {
        if (std::abs(dx_px) < 4 && std::abs(dy_px) < 4) return;
        drag_moved_ = true;
        detach_grid_tile(*tile);
    }

    float s = monitors_.get(cfg_.monitor_index).dpi_scale;
    double prop_x = drag_start_x_ + dx_px / s;
    double prop_y = drag_start_y_ + dy_px / s;

    if (hooks_.has_subscribers(OVERGRID_HOOK_TILE_MOVING)) {
        OvergridTileMoveCtx ctx{ build_tile_snapshot(*tile), prop_x, prop_y,
                                 cfg_.active_board().is_tile_anchored(*tile) ? 1 : 0, 0 };
        hooks_.invoke(OVERGRID_HOOK_TILE_MOVING, &ctx);
        if (ctx.cancel) return;
        prop_x = ctx.proposed_x;
        prop_y = ctx.proposed_y;
    }

    double w = tile->custom_width.value_or(420.0);
    double h = tile->custom_height.value_or(300.0);
    clamp_free_position(*tile, prop_x, prop_y, w, h, tile->free_x, tile->free_y);
    if (tile->kind == TileKind::NotesWidget) overlay_->sync_notes_editors();
    sync_all_windows(false, true);
}

void AppController::on_space_drag_end() {
    bool moved = drag_moved_;
    drag_tile_id_.clear();
    drag_moved_ = false;
    overlay_->set_drag_tile("");
    if (moved) {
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
    bool need_anim = overlay_->is_animating()
                  || (dock_bar_ && dock_bar_->is_animating())
                  || (chrome_ && chrome_->is_animating())
                  || (toast_ && toast_->has_active_toasts())
                  || (bubble_ && bubble_->is_animating())
                  || (picker_ && picker_->is_animating())
                  || (plugin_mgr_ui_ && plugin_mgr_ui_->is_animating())
                  || (board_name_ui_ && board_name_ui_->is_animating());

    if (need_anim && !anim_timer_running_) {
        // 8ms interval (~125Hz silky-smooth animations; shuts off completely to 0% CPU when idle!)
        SetTimer(overlay_->hwnd(), kAnimTimerId, 8, nullptr);
        anim_timer_running_ = true;
    } else if (!need_anim && anim_timer_running_) {
        KillTimer(overlay_->hwnd(), kAnimTimerId);
        anim_timer_running_ = false;
    }

    bool need_widget_tick = widgets_->has_running_timers() || !plugins_->widgets().empty();
    if (need_widget_tick && !widget_timer_running_) {
        SetTimer(overlay_->hwnd(), kWidgetTickTimerId, 200, nullptr);
        widget_timer_running_ = true;
    } else if (!need_widget_tick && widget_timer_running_) {
        KillTimer(overlay_->hwnd(), kWidgetTickTimerId);
        widget_timer_running_ = false;
    }
}

void AppController::render_dirty_windows() {
    if (overlay_) overlay_->render_if_needed();
    if (chrome_) chrome_->render_if_needed();
    if (dock_bar_) dock_bar_->render_if_needed();
    if (toast_) toast_->render_if_needed();
    if (bubble_) bubble_->render_if_needed();
    if (picker_) picker_->render_if_needed();
    if (plugin_mgr_ui_) plugin_mgr_ui_->render_if_needed();
    if (board_name_ui_) board_name_ui_->render_if_needed();
}

int AppController::run_message_loop() {
    render_dirty_windows();
    MSG msg{};
    while (true) {
        // Wait for Win32 messages OR second-instance activation event (0% CPU when idle!)
        DWORD wait_res = activate_event_
            ? MsgWaitForMultipleObjects(1, &activate_event_, FALSE, INFINITE, QS_ALLINPUT)
            : WAIT_OBJECT_0 + 1;

        if (activate_event_ && wait_res == WAIT_OBJECT_0) {
            set_overlay_open(true);
            show_notification("Overgrid уже запущен", "Активирован текущий экземпляр приложения", "ℹ");
        }

        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                shutdown_cleanly();
                return static_cast<int>(msg.wParam);
            }
            if (msg.message == WM_TIMER && msg.hwnd == overlay_->hwnd()) {
                if (msg.wParam == kAnimTimerId) {
                    double now = now_seconds();
                    overlay_->tick_animation(now);
                    if (dock_bar_) dock_bar_->tick(now);
                    if (chrome_) chrome_->tick(now);
                    if (toast_) toast_->tick(now);
                    if (bubble_) bubble_->tick(now);
                    if (picker_) picker_->tick(now);
                    if (plugin_mgr_ui_) plugin_mgr_ui_->tick(now);
                    if (board_name_ui_) board_name_ui_->tick(now);
                    update_animation_timer_state();
                } else if (msg.wParam == kWidgetTickTimerId) {
                    double now = now_seconds();
                    if (widgets_->tick_timers(cfg_.active_board())) overlay_->invalidate();
                    if (plugins_->needs_widget_redraw(now)) overlay_->invalidate();
                    update_animation_timer_state();
                } else if (msg.wParam == kSafetyAliveTimerId) {
                    dock_->check_alive_windows();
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
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        update_animation_timer_state();
        render_dirty_windows();
    }
}

void AppController::shutdown_cleanly() {
    if (shutting_down_) return;
    shutting_down_ = true;

    if (overlay_ && overlay_->hwnd()) {
        KillTimer(overlay_->hwnd(), kAnimTimerId);
        KillTimer(overlay_->hwnd(), kWidgetTickTimerId);
        KillTimer(overlay_->hwnd(), kSafetyAliveTimerId);
        KillTimer(overlay_->hwnd(), kDockSettleTimerId);
        KillTimer(overlay_->hwnd(), kInteractiveFlushTimerId);
    }
    unregister_hotkeys();
    remove_tray_icon();
    audio_.shutdown();

    if (input_hook_) input_hook_->set_active(false);
    if (dock_) dock_->undock_all();
    plugins_.reset();

    config_store_.save_now(cfg_);

    board_name_ui_.reset();
    plugin_mgr_ui_.reset();
    picker_.reset();
    bubble_.reset();
    toast_.reset();
    dock_bar_.reset();
    chrome_.reset();
    overlay_.reset();
}

} // namespace overgrid
