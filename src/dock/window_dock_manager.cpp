#include "dock/window_dock_manager.hpp"
#include <dwmapi.h>
#include <algorithm>
#include <cmath>

namespace overgrid {

namespace {
// In Win32, SetWindowPos(nonTopMost, someTopMostHwnd, ...) does NOT promote a window into
// the TopMost band! We must promote it to HWND_TOPMOST first, then place it directly below insert_after.
void set_window_pos_topmost_below(HWND hwnd, HWND insert_after, int x, int y, int w, int h, UINT flags) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (!insert_after || insert_after == HWND_TOPMOST) {
        SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, flags);
        return;
    }
    if ((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    SetWindowPos(hwnd, insert_after, x, y, w, h, flags);
}
} // namespace

WindowDockManager* WindowDockManager::s_instance_ = nullptr;

WindowDockManager::WindowDockManager(HINSTANCE hinst, MonitorCache& monitors, HookPipeline& hooks, Callbacks cb)
    : hinst_(hinst), monitors_(monitors), hooks_(hooks), cb_(std::move(cb)) {
    s_instance_ = this;

    // Only EVENT_SYSTEM_FOREGROUND is global (very low frequency); all heavy location/move/destroy
    // hooks are installed strictly per-PID only for actively docked applications!
    foreground_hook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        &WindowDockManager::static_win_event_proc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

WindowDockManager::~WindowDockManager() {
    if (foreground_hook_) {
        UnhookWinEvent(foreground_hook_);
        foreground_hook_ = nullptr;
    }
    undock_all();
    for (auto& [pid, entry] : pid_hooks_) {
        if (entry.loc_hook) UnhookWinEvent(entry.loc_hook);
        if (entry.move_hook) UnhookWinEvent(entry.move_hook);
        if (entry.destroy_hook) UnhookWinEvent(entry.destroy_hook);
    }
    pid_hooks_.clear();
    if (s_instance_ == this) s_instance_ = nullptr;
}

void CALLBACK WindowDockManager::static_win_event_proc(
    HWINEVENTHOOK, DWORD event, HWND hwnd, LONG id_object, LONG id_child, DWORD, DWORD) {
    if (s_instance_) {
        s_instance_->on_win_event(event, hwnd, id_object, id_child);
    }
}

void WindowDockManager::add_pid_hook(DWORD pid) {
    if (pid == 0) return;
    auto& entry = pid_hooks_[pid];
    entry.ref_count++;
    if (entry.ref_count == 1) {
        entry.loc_hook = SetWinEventHook(
            EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
            nullptr, &WindowDockManager::static_win_event_proc,
            pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        entry.move_hook = SetWinEventHook(
            EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND,
            nullptr, &WindowDockManager::static_win_event_proc,
            pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        entry.destroy_hook = SetWinEventHook(
            EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY,
            nullptr, &WindowDockManager::static_win_event_proc,
            pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
}

void WindowDockManager::release_pid_hook(DWORD pid) {
    auto it = pid_hooks_.find(pid);
    if (it == pid_hooks_.end()) return;
    it->second.ref_count--;
    if (it->second.ref_count <= 0) {
        if (it->second.loc_hook) UnhookWinEvent(it->second.loc_hook);
        if (it->second.move_hook) UnhookWinEvent(it->second.move_hook);
        if (it->second.destroy_hook) UnhookWinEvent(it->second.destroy_hook);
        pid_hooks_.erase(it);
    }
}

HWND WindowDockManager::get_open_insert_after() const {
    if (current_overlay_open_ && top_barrier_hwnd_ && IsWindow(top_barrier_hwnd_) && IsWindowVisible(top_barrier_hwnd_)) {
        return top_barrier_hwnd_;
    }
    return HWND_TOPMOST;
}

std::unordered_set<HWND> WindowDockManager::get_docked_handles() const {
    std::unordered_set<HWND> s;
    for (const auto& [hwnd, _] : by_hwnd_) s.insert(hwnd);
    return s;
}

bool WindowDockManager::is_hwnd_docked(HWND hwnd) const {
    if (!hwnd) return false;
    if (by_hwnd_.contains(hwnd)) return true;
    if (HWND root = GetAncestor(hwnd, GA_ROOT); root && by_hwnd_.contains(root)) return true;
    if (HWND owner = GetAncestor(hwnd, GA_ROOTOWNER); owner && by_hwnd_.contains(owner)) return true;
    return false;
}

bool WindowDockManager::is_scaled_preview(const std::string& tile_id) const {
    auto it = docked_.find(tile_id);
    return it != docked_.end() && it->second->is_scaled_preview;
}

HWND WindowDockManager::get_active_docked_handle(const std::string& tile_id) const {
    auto it = docked_.find(tile_id);
    if (it == docked_.end()) return nullptr;
    const auto& st = *it->second;
    if (st.board_id != active_board_id_ || st.is_parked_inactive_board) return nullptr;
    if (st.is_scaled_preview) {
        return (st.thumb_host && st.thumb_host->is_visible()) ? st.thumb_host->hwnd() : nullptr;
    }
    if (st.is_parked_anti_occlusion) return nullptr;
    return IsWindow(st.handle) ? st.handle : nullptr;
}

void WindowDockManager::set_active_board(const std::string& board_id) {
    active_board_id_ = board_id;
    for (auto& [_, st] : docked_) {
        if (!IsWindow(st->handle)) continue;
        if (st->board_id != active_board_id_) {
            if (st->thumb_host) st->thumb_host->hide();
            park_inactive_board(*st);
        } else if (st->is_parked_inactive_board) {
            st->is_parked_inactive_board = false;
            st->has_last_rect = false;
        }
    }
}

bool WindowDockManager::dock_window(const std::string& board_id, const std::string& tile_id,
                                    HWND hwnd, const std::string& process_name, const std::string& title) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    if (hooks_.has_subscribers(OVERGRID_HOOK_WINDOW_DOCKING)) {
        OvergridWindowDockCtx ctx{};
        if (cb_.get_tile_snapshot) {
            if (auto snap = cb_.get_tile_snapshot(tile_id)) ctx.tile = *snap;
        }
        ctx.window_handle = reinterpret_cast<uintptr_t>(hwnd);
        ctx.process_name = process_name.c_str();
        ctx.title = title.c_str();
        ctx.cancel = 0;
        hooks_.invoke(OVERGRID_HOOK_WINDOW_DOCKING, &ctx);
        if (ctx.cancel) return false;
    }

    // Verify UIPI / write permission before docking so elevated/protected windows never
    // leave half-docked tiles that corrupt Z-order or prevent the overlay from opening.
    SetLastError(0);
    if (!SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING)) {
        if (GetLastError() == ERROR_ACCESS_DENIED) {
            return false;
        }
    }

    undock_window(tile_id);
    if (auto it = by_hwnd_.find(hwnd); it != by_hwnd_.end()) {
        undock_window(it->second->tile_id);
    }

    bool was_zoomed = IsZoomed(hwnd) != FALSE;
    if (IsIconic(hwnd) || was_zoomed) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    RECT orig_rc{};
    GetWindowRect(hwnd, &orig_rc);
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    auto st = std::make_unique<DockedState>();
    st->board_id = board_id;
    st->tile_id = tile_id;
    st->handle = hwnd;
    st->pid = pid;
    st->original_rect = orig_rc;
    st->original_style = style;
    st->original_ex_style = ex_style;
    st->was_topmost = (ex_style & WS_EX_TOPMOST) != 0;
    st->had_layered_style = (ex_style & WS_EX_LAYERED) != 0;
    st->originally_had_caption = (style & WS_CAPTION) == WS_CAPTION;

    auto* raw = st.get();
    docked_[tile_id] = std::move(st);
    by_hwnd_[hwnd] = raw;

    add_pid_hook(pid);
    lock_native_resize(*raw);
    if (was_zoomed) {
        // Cross-process SW_RESTORE completes asynchronously; prevent sync_all() from
        // misclassifying a freshly un-maximized window as borderless fullscreen.
        raw->just_restored_until = now_seconds() + 0.45;
    }
    // Defer shadow margin caching until the window is restored and placed into its target cell
    // so DWMWA_EXTENDED_FRAME_BOUNDS reflects the post-lock frame on the target monitor's DPI.
    raw->has_cached_shadows = false;
    return true;
}

void WindowDockManager::undock_window(const std::string& tile_id) {
    cleanup_entry(tile_id, true);
}

void WindowDockManager::undock_board(const std::string& board_id) {
    std::vector<std::string> ids;
    for (const auto& [id, st] : docked_) {
        if (st->board_id == board_id) ids.push_back(id);
    }
    for (const auto& id : ids) cleanup_entry(id, true);
}

void WindowDockManager::undock_all() {
    std::vector<std::string> ids;
    ids.reserve(docked_.size());
    for (const auto& [id, _] : docked_) ids.push_back(id);
    for (const auto& id : ids) cleanup_entry(id, true);
}

void WindowDockManager::cleanup_entry(const std::string& tile_id, bool restore_window) {
    auto it = docked_.find(tile_id);
    if (it == docked_.end()) return;
    auto st = std::move(it->second);
    docked_.erase(it);
    by_hwnd_.erase(st->handle);
    release_pid_hook(st->pid);

    if (st->thumb_host) {
        st->thumb_host->unregister();
        st->thumb_host.reset();
    }

    if (restore_window && IsWindow(st->handle)) {
        clear_clip_region(*st);
        restore_direct_transparency(*st);
        restore_native_resize(*st);

        HWND insert_after = st->was_topmost ? HWND_TOPMOST : HWND_NOTOPMOST;
        int w = std::max<int>(200, st->original_rect.right - st->original_rect.left);
        int h = std::max<int>(150, st->original_rect.bottom - st->original_rect.top);
        SetWindowPos(st->handle, insert_after,
                     st->original_rect.left, st->original_rect.top, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
    }
}

void WindowDockManager::check_alive_windows() {
    std::vector<std::string> dead;
    for (const auto& [id, st] : docked_) {
        if (!IsWindow(st->handle)) dead.push_back(id);
    }
    for (const auto& id : dead) {
        cleanup_entry(id, false);
        if (cb_.on_window_closed) cb_.on_window_closed(id);
    }
}

void WindowDockManager::on_win_event(DWORD event, HWND hwnd, LONG id_object, LONG id_child) {
    if (in_win_event_) return;
    struct ReentrancyGuard {
        bool& flag;
        ~ReentrancyGuard() { flag = false; }
    } guard{ in_win_event_ };
    in_win_event_ = true;

    if (event == EVENT_OBJECT_DESTROY) {
        if (id_object == OBJID_WINDOW && id_child == 0) {
            if (auto it = by_hwnd_.find(hwnd); it != by_hwnd_.end()) {
                std::string tile_id = it->second->tile_id;
                cleanup_entry(tile_id, false);
                if (cb_.on_window_closed) cb_.on_window_closed(tile_id);
            }
        }
        return;
    }

    if (event == EVENT_SYSTEM_FOREGROUND) {
        if (auto it = by_hwnd_.find(hwnd); it != by_hwnd_.end()) {
            if (current_overlay_open_) {
                auto* st = it->second;
                if (st->board_id == active_board_id_) {
                    if (cb_.on_window_activated) cb_.on_window_activated(st->tile_id);
                    if (!st->is_parked_inactive_board && !st->is_parked_anti_occlusion && st->has_last_rect) {
                        evaluate_bounds_and_fullscreen(*st, true);
                    }
                }
            }
        } else if (hwnd && !is_hwnd_docked(hwnd)) {
            if (cb_.on_external_foreground_changed) {
                cb_.on_external_foreground_changed(hwnd);
            }
        }
        return;
    }

    if (event == EVENT_SYSTEM_MOVESIZESTART || event == EVENT_SYSTEM_MOVESIZEEND) {
        if (is_applying_pos_) return;
        auto it = by_hwnd_.find(hwnd);
        if (it == by_hwnd_.end()) return;
        auto* st = it->second;
        if (st->board_id != active_board_id_ || st->is_parked_inactive_board || !st->has_last_rect || !IsWindow(hwnd))
            return;
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);

        if (event == EVENT_SYSTEM_MOVESIZESTART) {
            PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
            snap_to_cell(*st, true);
        } else {
            snap_to_cell(*st, false);
        }
        if (cb_.on_needs_settle) cb_.on_needs_settle();
        return;
    }

    if (is_applying_pos_ || id_object != OBJID_WINDOW || id_child != 0) return;
    auto it = by_hwnd_.find(hwnd);
    if (it == by_hwnd_.end()) return;
    auto* st = it->second;
    if (st->board_id != active_board_id_ || st->is_parked_inactive_board || !st->has_last_rect || !IsWindow(hwnd))
        return;
    if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
        snap_to_cell(*st, false);
        if (cb_.on_needs_settle) cb_.on_needs_settle();
        return;
    }
    double now = now_seconds();
    if (now < st->ignore_events_until) return;

    // When the overlay is hidden (HUD mode), avoid tight SetWindowPos <-> LOCATIONCHANGE
    // feedback loops from browsers/media apps that can starve WM_TIMER and overlay rendering.
    if (!current_overlay_open_) {
        if (st->is_parked_anti_occlusion || st->is_scaled_preview) return;
        if ((now - st->last_hidden_enforce_sec) < 0.15) return;
        st->last_hidden_enforce_sec = now;
    }

    evaluate_bounds_and_fullscreen(*st, true);
}

void WindowDockManager::sync_all(
    bool is_overlay_open,
    int default_hidden_opacity,
    const std::unordered_map<std::string, RECT>& cell_rects,
    const std::unordered_map<std::string, int>& per_tile_opacities,
    const std::unordered_map<std::string, bool>& per_tile_visible_when_hidden,
    bool force,
    bool interactive) {

    current_overlay_open_ = is_overlay_open;
    current_hidden_opacity_ = default_hidden_opacity;
    if (!interactive) check_alive_windows();

    struct PendingMove {
        DockedState* st;
        RECT cell_rect;
        RECT adjusted_rect;
        HWND insert_after;
        int opacity;
        bool is_hidden;
        bool size_unchanged;
    };
    std::vector<PendingMove> batch_moves;
    batch_moves.reserve(docked_.size());

    for (auto& [tile_id, st_ptr] : docked_) {
        auto& st = *st_ptr;
        if (st.board_id != active_board_id_) {
            if (!st.is_parked_inactive_board) park_inactive_board(st);
            continue;
        }

        bool vis_hidden = true;
        if (auto it = per_tile_visible_when_hidden.find(tile_id); it != per_tile_visible_when_hidden.end())
            vis_hidden = it->second;

        int tile_op = default_hidden_opacity;
        if (auto it = per_tile_opacities.find(tile_id); it != per_tile_opacities.end())
            tile_op = it->second;
        int eff_hidden_op = vis_hidden ? std::clamp(tile_op, 0, 100) : 0;

        auto rect_it = cell_rects.find(tile_id);
        if (rect_it == cell_rects.end()) {
            if (!is_overlay_open && (!vis_hidden || eff_hidden_op <= 0)) {
                st.cur_tile_hidden_opacity = eff_hidden_op;
                st.cur_tile_visible_when_hidden = vis_hidden;
                st.last_overlay_open = 0;
                st.last_opacity = eff_hidden_op;
                st.last_visible_when_hidden = vis_hidden;
                park_inactive_board(st);
            }
            continue;
        }

        RECT rect = rect_it->second;
        bool prev_has_rect = st.has_last_rect;
        RECT prev_rect = st.last_target_rect;
        bool r_changed = force || st.is_parked_inactive_board || rect_changed(st.has_last_rect, st.last_target_rect, rect);
        bool m_changed = force || (st.last_overlay_open != (is_overlay_open ? 1 : 0));
        bool o_changed = force || (!is_overlay_open && (st.last_opacity != eff_hidden_op || st.last_visible_when_hidden != vis_hidden));

        if (!r_changed && !m_changed && !o_changed) continue;

        bool size_unchanged = prev_has_rect && !m_changed && !st.is_parked_inactive_board &&
            std::abs((prev_rect.right - prev_rect.left) - (rect.right - rect.left)) <= 1 &&
            std::abs((prev_rect.bottom - prev_rect.top) - (rect.bottom - rect.top)) <= 1;

        if (r_changed || m_changed) st.rapid_fight_count = 0;

        st.cur_tile_hidden_opacity = eff_hidden_op;
        st.cur_tile_visible_when_hidden = vis_hidden;
        st.is_parked_inactive_board = false;
        st.last_target_rect = rect;
        st.has_last_rect = true;
        st.last_overlay_open = is_overlay_open ? 1 : 0;
        st.last_opacity = is_overlay_open ? 100 : eff_hidden_op;
        st.last_visible_when_hidden = vis_hidden;

        if (is_overlay_open) {
            restore_direct_transparency(st);
            if (!interactive) {
                RECT cur_rc{};
                if (GetWindowRect(st.handle, &cur_rc) && is_borderless_fullscreen(st, cur_rc)) {
                    st.is_fullscreen_confined = true;
                    if (st.is_scaled_preview) {
                        enter_scaled_preview(st, rect, 100);
                    } else {
                        st.is_parked_anti_occlusion = false;
                        if (st.thumb_host) st.thumb_host->hide();
                        apply_fullscreen_clamp(st, rect, true);
                    }
                    continue;
                }
                st.is_fullscreen_confined = false;
                st.is_parked_anti_occlusion = false;
                if (st.is_scaled_preview) {
                    st.is_scaled_preview = false;
                    if (cb_.on_scaled_changed) cb_.on_scaled_changed(st.tile_id, false);
                }
            }

            int op = 100;
            if (!apply_position_hook(st, rect, false, op)) continue;

            // Clear any previous clip region before resizing so expanding cells immediately reveal full content
            if (st.is_scaled_preview && interactive) {
                if (st.thumb_host && st.thumb_host->is_visible()) {
                    st.thumb_host->move_to_rect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
                }
                continue;
            }
            if (st.thumb_host) st.thumb_host->hide();
            if (st.is_region_clipped && !size_unchanged) clear_clip_region(st);
            if (!interactive) {
                if (!st.has_cached_shadows) refresh_shadow_margins(st);
                if (IsIconic(st.handle) || IsZoomed(st.handle)) ShowWindow(st.handle, SW_RESTORE);
            }
            if (op < 100) apply_direct_transparency(st, op, false);

            RECT target_adj = st.is_fullscreen_confined ? rect : compensate_shadow_margins(st, rect);
            batch_moves.push_back({ &st, rect, target_adj, get_open_insert_after(), op, false, size_unchanged });
        } else if (!vis_hidden) {
            park_inactive_board(st);
        } else {
            RECT cur_rc{};
            bool is_fs = st.is_fullscreen_confined || (GetWindowRect(st.handle, &cur_rc) && is_borderless_fullscreen(st, cur_rc));
            st.is_fullscreen_confined = is_fs;

            int op = eff_hidden_op;
            if (!apply_position_hook(st, rect, is_fs, op)) continue;

            if (st.is_scaled_preview && !is_fs) {
                park_topmost_1px(st);
                if (op > 0) {
                    if (!st.thumb_host) st.thumb_host = std::make_unique<DwmThumbnailHost>(hinst_);
                    st.thumb_host->attach_source(st.handle);
                    st.thumb_host->update_bounds_and_opacity(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, op);
                } else if (st.thumb_host) {
                    st.thumb_host->hide();
                }
                continue;
            }

            if (st.thumb_host) st.thumb_host->hide();
            st.is_parked_anti_occlusion = false;

            if (apply_direct_transparency(st, op, true)) {
                RECT target = is_fs ? rect : compensate_shadow_margins(st, rect);
                batch_moves.push_back({ &st, rect, target, HWND_TOPMOST, op, true, false });
            } else {
                park_topmost_1px(st);
                if (op > 0) {
                    if (!st.thumb_host) st.thumb_host = std::make_unique<DwmThumbnailHost>(hinst_);
                    st.thumb_host->attach_source(st.handle);
                    st.thumb_host->update_bounds_and_opacity(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, op);
                }
            }
        }
    }

    if (!batch_moves.empty()) {
        is_applying_pos_ = true;
        double now = now_seconds();
        if (interactive) {
            // Direct per-window positioning: synchronous SWP_NOSIZE for responsive pure moves
            // (exact 1:1 DWM lockstep), async for resizes or hung windows.
            for (const auto& m : batch_moves) {
                m.st->ignore_events_until = now + 0.10;
                m.st->ignore_events_interactive = true;
                int w = std::max<int>(60, m.adjusted_rect.right - m.adjusted_rect.left);
                int h = std::max<int>(50, m.adjusted_rect.bottom - m.adjusted_rect.top);
                bool sync_pure_move = m.size_unchanged && !IsHungAppWindow(m.st->handle);
                UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING;
                if (m.size_unchanged) flags |= SWP_NOSIZE;
                if (!sync_pure_move) flags |= SWP_ASYNCWINDOWPOS;
                SetWindowPos(m.st->handle, nullptr, m.adjusted_rect.left, m.adjusted_rect.top, w, h, flags);
            }
            is_applying_pos_ = false;
        } else {
            // Synchronous TopMost placement + pixel-exact DWM frame calibration & containment
            for (const auto& m : batch_moves) {
                m.st->ignore_events_until = now + (m.is_hidden ? 0.14 : 0.08);
                m.st->ignore_events_interactive = false;
                int w = std::max<int>(60, m.adjusted_rect.right - m.adjusted_rect.left);
                int h = std::max<int>(50, m.adjusted_rect.bottom - m.adjusted_rect.top);
                UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSENDCHANGING;
                set_window_pos_topmost_below(m.st->handle, m.insert_after, m.adjusted_rect.left, m.adjusted_rect.top, w, h, flags);
            }
            is_applying_pos_ = false;

            for (const auto& m : batch_moves) {
                if (m.st->is_fullscreen_confined) {
                    apply_fullscreen_clamp(*m.st, m.cell_rect, true);
                } else {
                    calibrate_and_enforce_containment(*m.st, m.cell_rect, m.opacity);
                }
            }
        }
    }
}

void WindowDockManager::settle_bounds() {
    if (!current_overlay_open_) return;
    for (auto& [_, st_ptr] : docked_) {
        auto& st = *st_ptr;
        if (st.board_id != active_board_id_ || st.is_parked_inactive_board ||
            st.is_parked_anti_occlusion || st.is_scaled_preview ||
            !st.has_last_rect || !IsWindow(st.handle)) {
            continue;
        }
        st.ignore_events_interactive = false;
        if (st.is_fullscreen_confined) {
            evaluate_bounds_and_fullscreen(st, false);
            continue;
        }
        if (IsIconic(st.handle) || IsZoomed(st.handle)) ShowWindow(st.handle, SW_RESTORE);
        LONG_PTR cur_style = GetWindowLongPtrW(st.handle, GWL_STYLE);
        if ((cur_style & (WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX)) != 0) {
            lock_native_resize(st);
        }
        calibrate_and_enforce_containment(st, st.last_target_rect, 100);
    }
}

void WindowDockManager::enforce_all_bounds() {
    if (!current_overlay_open_) return;
    for (auto& [_, st_ptr] : docked_) {
        auto& st = *st_ptr;
        if (st.board_id != active_board_id_ || st.is_parked_inactive_board ||
            st.is_parked_anti_occlusion || st.is_scaled_preview ||
            !st.has_last_rect || !IsWindow(st.handle)) {
            continue;
        }
        if (IsIconic(st.handle)) {
            ShowWindow(st.handle, SW_RESTORE);
            snap_to_cell(st, false);
            continue;
        }
        evaluate_bounds_and_fullscreen(st, false);
    }
}

bool WindowDockManager::move_dragged_window_sync(const std::string& tile_id, const RECT& cell_rect) {
    auto it = docked_.find(tile_id);
    if (it == docked_.end()) return false;
    auto& st = *it->second;
    if (st.board_id != active_board_id_ || st.is_parked_inactive_board || !IsWindow(st.handle)) return false;

    double now = now_seconds();
    st.last_target_rect = cell_rect;
    st.has_last_rect = true;
    st.ignore_events_until = now + 0.14;
    st.ignore_events_interactive = true;

    if (st.is_scaled_preview && st.thumb_host && st.thumb_host->is_visible()) {
        st.thumb_host->move_to_rect(cell_rect.left, cell_rect.top,
                                    cell_rect.right - cell_rect.left,
                                    cell_rect.bottom - cell_rect.top);
        return true;
    }

    RECT target_adj = st.is_fullscreen_confined ? cell_rect : compensate_shadow_margins(st, cell_rect);
    RECT cur_wr{};
    if (GetWindowRect(st.handle, &cur_wr) &&
        cur_wr.left == target_adj.left && cur_wr.top == target_adj.top) {
        return true;
    }

    is_applying_pos_ = true;
    UINT flags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING;
    if (IsHungAppWindow(st.handle)) flags |= SWP_ASYNCWINDOWPOS;
    SetWindowPos(st.handle, nullptr, target_adj.left, target_adj.top, 0, 0, flags);
    is_applying_pos_ = false;
    return true;
}

std::optional<RECT> WindowDockManager::get_live_visible_rect(const std::string& tile_id) const {
    auto it = docked_.find(tile_id);
    if (it == docked_.end()) return std::nullopt;
    const auto& st = *it->second;
    if (st.board_id != active_board_id_ || st.is_parked_inactive_board) return std::nullopt;

    if (st.is_scaled_preview && st.thumb_host && st.thumb_host->is_visible()) {
        RECT tr{};
        if (GetWindowRect(st.thumb_host->hwnd(), &tr)) return tr;
        return std::nullopt;
    }
    if (st.is_parked_anti_occlusion || !IsWindow(st.handle)) return std::nullopt;

    RECT wr{};
    if (!GetWindowRect(st.handle, &wr)) return std::nullopt;
    if (st.is_fullscreen_confined) return wr;
    if (st.is_region_clipped) {
        RECT rgn_box{};
        if (GetWindowRgnBox(st.handle, &rgn_box) != 0) {
            return RECT{
                wr.left + rgn_box.left,
                wr.top + rgn_box.top,
                wr.left + rgn_box.right,
                wr.top + rgn_box.bottom
            };
        }
    }
    if (st.has_cached_shadows) {
        return RECT{
            wr.left + st.shadow_left,
            wr.top + st.shadow_top,
            wr.right - st.shadow_right,
            wr.bottom - st.shadow_bottom
        };
    }
    return wr;
}

void WindowDockManager::evaluate_bounds_and_fullscreen(DockedState& st, bool from_hook) {
    if (!st.has_last_rect) return;
    RECT cur_rc{};
    if (!GetWindowRect(st.handle, &cur_rc)) return;

    const RECT& cell = st.last_target_rect;
    bool is_fs = is_borderless_fullscreen(st, cur_rc);

    if (is_fs) {
        bool outside =
            std::abs(cur_rc.left - cell.left) > 4 ||
            std::abs(cur_rc.top - cell.top) > 4 ||
            std::abs((cur_rc.right - cur_rc.left) - (cell.right - cell.left)) > 8 ||
            std::abs((cur_rc.bottom - cur_rc.top) - (cell.bottom - cell.top)) > 8;
        bool lost_topmost = (GetWindowLongPtrW(st.handle, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;

        if (st.is_parked_anti_occlusion && st.is_fullscreen_confined) return;
        if (!st.is_fullscreen_confined || outside || lost_topmost) {
            st.is_fullscreen_confined = true;
            st.is_parked_anti_occlusion = false;
            if (st.is_scaled_preview) {
                st.is_scaled_preview = false;
                if (cb_.on_scaled_changed) cb_.on_scaled_changed(st.tile_id, false);
            }
            if (st.thumb_host) st.thumb_host->hide();
            apply_fullscreen_clamp(st, cell, !from_hook);
        }
        return;
    }

    if (st.is_fullscreen_confined && !is_fs) {
        st.is_fullscreen_confined = false;
        st.is_parked_anti_occlusion = false;
        lock_native_resize(st);
        snap_to_cell(st, false);
        if (cb_.on_needs_settle) cb_.on_needs_settle();
        return;
    }

    if (!st.is_parked_anti_occlusion && !st.is_scaled_preview) {
        LONG_PTR cur_style = GetWindowLongPtrW(st.handle, GWL_STYLE);
        if ((cur_style & (WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX)) != 0) {
            lock_native_resize(st);
        }

        RECT visible = get_visible_rect(st.handle);
        RECT unclipped = get_unclipped_visible_rect(st);
        bool is_zoomed = IsZoomed(st.handle) != FALSE;
        bool lost_topmost = (GetWindowLongPtrW(st.handle, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;

        bool out_of_bounds = false;
        if (st.is_region_clipped) {
            bool drifted = std::abs(unclipped.left - cell.left) > 2 || std::abs(unclipped.top - cell.top) > 2;
            bool undersized = unclipped.right < cell.right - 2 || unclipped.bottom < cell.bottom - 2;
            RECT rgn_box{};
            int rtype = GetWindowRgnBox(st.handle, &rgn_box);
            bool broken = rtype == 0 ||
                cur_rc.left + rgn_box.left < cell.left - 2 ||
                cur_rc.top + rgn_box.top < cell.top - 2 ||
                cur_rc.left + rgn_box.right > cell.right + 2 ||
                cur_rc.top + rgn_box.bottom > cell.bottom + 2;
            out_of_bounds = is_zoomed || lost_topmost || drifted || undersized || broken;
        } else {
            out_of_bounds = is_zoomed || lost_topmost ||
                std::abs(visible.left - cell.left) > 1 ||
                std::abs(visible.top - cell.top) > 1 ||
                std::abs(visible.right - cell.right) > 1 ||
                std::abs(visible.bottom - cell.bottom) > 1;
        }

        if (out_of_bounds) {
            if (from_hook && (now_seconds() - st.last_native_snap) < 0.004) return;
            snap_to_cell(st, from_hook);
            if (from_hook && cb_.on_needs_settle) cb_.on_needs_settle();
        }
    }
}

void WindowDockManager::snap_to_cell(DockedState& st, bool force_cancel_mode) {
    if (!st.has_last_rect || !IsWindow(st.handle)) return;
    if (st.is_parked_anti_occlusion || st.is_parked_inactive_board || st.is_scaled_preview) return;

    const RECT& cell = st.last_target_rect;
    double now = now_seconds();
    if ((now - st.last_fight_check) < 0.65) st.rapid_fight_count++;
    else st.rapid_fight_count = 1;
    st.last_fight_check = now;
    st.last_native_snap = now;

    if (force_cancel_mode) PostMessageW(st.handle, WM_CANCELMODE, 0, 0);

    bool only_reposition = st.is_region_clipped && st.rapid_fight_count >= 3;

    is_applying_pos_ = true;
    st.ignore_events_until = now + 0.025;
    if (IsZoomed(st.handle)) ShowWindow(st.handle, SW_RESTORE);
    RECT adj = compensate_shadow_margins(st, cell);
    UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSENDCHANGING;
    if (only_reposition) flags |= SWP_NOSIZE;
    set_window_pos_topmost_below(st.handle, get_open_insert_after(),
                                 adj.left, adj.top,
                                 std::max<int>(60, adj.right - adj.left),
                                 std::max<int>(50, adj.bottom - adj.top), flags);
    is_applying_pos_ = false;

    if (only_reposition) {
        enforce_containment(st, cell, current_overlay_open_ ? 100 : st.cur_tile_hidden_opacity);
    } else {
        calibrate_and_enforce_containment(st, cell, current_overlay_open_ ? 100 : st.cur_tile_hidden_opacity);
    }
    if (current_overlay_open_ && cb_.on_needs_zorder_sync) cb_.on_needs_zorder_sync();
}

void WindowDockManager::calibrate_and_enforce_containment(DockedState& st, const RECT& cell, int opacity) {
    if (!IsWindow(st.handle)) return;

    // Re-measure true DWM extended frame bounds on the window's current monitor/DPI
    if (!st.is_region_clipped) {
        refresh_shadow_margins(st);
    }

    // Measure exact visible bounds vs cell bounds; correct BOTH oversized AND undersized mismatches!
    RECT vis = get_visible_rect(st.handle);
    int dl = cell.left - vis.left;
    int dt = cell.top - vis.top;
    int dr = cell.right - vis.right;
    int db = cell.bottom - vis.bottom;

    if (std::abs(dl) > 1 || std::abs(dt) > 1 || std::abs(dr) > 1 || std::abs(db) > 1) {
        RECT wr{};
        if (GetWindowRect(st.handle, &wr)) {
            int new_l = wr.left + dl;
            int new_t = wr.top + dt;
            int new_w = std::max<int>(60, (wr.right - wr.left) + (dr - dl));
            int new_h = std::max<int>(50, (wr.bottom - wr.top) + (db - dt));
            is_applying_pos_ = true;
            st.ignore_events_until = now_seconds() + 0.025;
            set_window_pos_topmost_below(st.handle, current_overlay_open_ ? get_open_insert_after() : HWND_TOPMOST,
                                         new_l, new_t, new_w, new_h,
                                         SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSENDCHANGING);
            is_applying_pos_ = false;
            if (!st.is_region_clipped) {
                refresh_shadow_margins(st);
            }
        }
    }

    enforce_containment(st, cell, opacity);
}

void WindowDockManager::enforce_containment(DockedState& st, const RECT& cell, int opacity) {
    RECT unclipped = get_unclipped_visible_rect(st);
    int cw = cell.right - cell.left;
    int ch = cell.bottom - cell.top;
    int uw = unclipped.right - unclipped.left;
    int uh = unclipped.bottom - unclipped.top;

    bool overflows = uw > cw + 2 || uh > ch + 2 ||
                     unclipped.left < cell.left - 2 || unclipped.top < cell.top - 2 ||
                     unclipped.right > cell.right + 2 || unclipped.bottom > cell.bottom + 2;

    if (overflows || st.rapid_fight_count >= 2) {
        if (apply_clip_region(st, cell)) {
            if (st.thumb_host) st.thumb_host->hide();
            st.is_parked_anti_occlusion = false;
            if (st.is_scaled_preview) {
                st.is_scaled_preview = false;
                if (cb_.on_scaled_changed) cb_.on_scaled_changed(st.tile_id, false);
            }
        } else {
            enter_scaled_preview(st, cell, opacity);
        }
    } else {
        clear_clip_region(st);
        st.is_parked_anti_occlusion = false;
        if (st.is_scaled_preview) {
            st.is_scaled_preview = false;
            if (cb_.on_scaled_changed) cb_.on_scaled_changed(st.tile_id, false);
        }
    }
}

void WindowDockManager::apply_fullscreen_clamp(DockedState& st, const RECT& cell, bool allow_dwm_fallback) {
    if (!IsWindow(st.handle) || st.board_id != active_board_id_) return;
    RECT cur{};
    if (GetWindowRect(st.handle, &cur) && !is_borderless_fullscreen(st, cur)) {
        st.is_fullscreen_confined = false;
        return;
    }

    RECT target = st.has_last_rect ? st.last_target_rect : cell;
    int opacity = current_overlay_open_ ? 100 : (st.cur_tile_visible_when_hidden ? st.cur_tile_hidden_opacity : 0);
    if (!current_overlay_open_ && !st.cur_tile_visible_when_hidden) {
        park_inactive_board(st);
        return;
    }
    if (!apply_position_hook(st, target, true, opacity)) return;

    is_applying_pos_ = true;
    st.ignore_events_until = now_seconds() + 0.04;
    st.ignore_events_interactive = false;
    clear_clip_region(st);
    if (IsZoomed(st.handle)) ShowWindow(st.handle, SW_RESTORE);
    if (current_overlay_open_ && opacity >= 100) restore_direct_transparency(st);

    set_window_pos_topmost_below(st.handle, get_open_insert_after(),
                                 target.left, target.top,
                                 std::max<int>(80, target.right - target.left),
                                 std::max<int>(60, target.bottom - target.top),
                                 SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSENDCHANGING);

    if (!current_overlay_open_ || opacity < 100) {
        apply_direct_transparency(st, opacity, !current_overlay_open_);
    }
    is_applying_pos_ = false;

    RECT actual{};
    if (GetWindowRect(st.handle, &actual)) {
        bool overflows = actual.left < target.left - 2 || actual.top < target.top - 2 ||
                         actual.right > target.right + 2 || actual.bottom > target.bottom + 2;
        if (overflows) {
            bool severe = (actual.right - actual.left) > (target.right - target.left) + 16 ||
                          (actual.bottom - actual.top) > (target.bottom - target.top) + 16;
            if (allow_dwm_fallback && severe) {
                enter_scaled_preview(st, target, opacity);
            } else if (!apply_clip_region(st, target) && allow_dwm_fallback) {
                enter_scaled_preview(st, target, opacity);
            }
        } else {
            clear_clip_region(st);
        }
    }
    if (cb_.on_needs_settle) cb_.on_needs_settle();
    if (current_overlay_open_ && cb_.on_needs_zorder_sync) cb_.on_needs_zorder_sync();
}

void WindowDockManager::enter_scaled_preview(DockedState& st, const RECT& rect, int opacity) {
    park_topmost_1px(st);
    if (opacity > 0) {
        if (!st.thumb_host) st.thumb_host = std::make_unique<DwmThumbnailHost>(hinst_);
        st.thumb_host->attach_source(st.handle);
        st.thumb_host->update_bounds_and_opacity(
            rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, opacity, get_open_insert_after());
    } else if (st.thumb_host) {
        st.thumb_host->hide();
    }
    if (!st.is_scaled_preview) {
        st.is_scaled_preview = true;
        if (cb_.on_scaled_changed) cb_.on_scaled_changed(st.tile_id, true);
    }
    if (current_overlay_open_ && cb_.on_needs_zorder_sync) cb_.on_needs_zorder_sync();
}

void WindowDockManager::park_inactive_board(DockedState& st) {
    if (st.is_parked_inactive_board) return;
    if (st.thumb_host) st.thumb_host->hide();
    clear_clip_region(st);

    RECT rightmost = monitors_.virtual_rightmost_bounds();
    is_applying_pos_ = true;
    st.ignore_events_until = now_seconds() + 0.22;
    apply_direct_transparency(st, 0, true);
    SetWindowPos(st.handle, HWND_BOTTOM,
                 rightmost.right + 100, rightmost.top + 40, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
    st.is_parked_inactive_board = true;
    is_applying_pos_ = false;
}

void WindowDockManager::park_topmost_1px(DockedState& st) {
    clear_clip_region(st);
    RECT rightmost = monitors_.virtual_rightmost_bounds();
    is_applying_pos_ = true;
    st.ignore_events_until = now_seconds() + 0.22;
    LONG_PTR ex = GetWindowLongPtrW(st.handle, GWL_EXSTYLE);
    SetWindowLongPtrW(st.handle, GWL_EXSTYLE, ex | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    if (SetLayeredWindowAttributes(st.handle, 0, 255, LWA_ALPHA)) st.is_direct_layered_applied = true;
    SetWindowPos(st.handle, HWND_TOPMOST,
                 rightmost.right - 1, rightmost.top + 80, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
    st.is_parked_anti_occlusion = true;
    is_applying_pos_ = false;
}

void WindowDockManager::bring_to_front(const std::string& tile_id) {
    auto it = docked_.find(tile_id);
    if (it == docked_.end()) return;
    auto& st = *it->second;
    if (!IsWindow(st.handle) || st.board_id != active_board_id_ || st.is_parked_inactive_board) return;
    if (st.is_scaled_preview || st.is_parked_anti_occlusion) return;

    restore_direct_transparency(st);
    SetForegroundWindow(st.handle);
    if (current_overlay_open_ && cb_.on_window_activated) cb_.on_window_activated(tile_id);
}

bool WindowDockManager::apply_position_hook(DockedState& st, RECT& target, bool is_fs, int& opacity) {
    if (!hooks_.has_subscribers(OVERGRID_HOOK_WINDOW_POSITIONING)) return true;

    OvergridWindowPosCtx ctx{};
    if (cb_.get_tile_snapshot) {
        if (auto snap = cb_.get_tile_snapshot(st.tile_id)) ctx.tile = *snap;
    }
    ctx.window_handle = reinterpret_cast<uintptr_t>(st.handle);
    ctx.left = target.left;
    ctx.top = target.top;
    ctx.width = target.right - target.left;
    ctx.height = target.bottom - target.top;
    ctx.is_fullscreen = is_fs ? 1 : 0;
    ctx.opacity = opacity;
    ctx.cancel = 0;

    hooks_.invoke(OVERGRID_HOOK_WINDOW_POSITIONING, &ctx);
    if (ctx.cancel) return false;

    target.left = ctx.left;
    target.top = ctx.top;
    target.right = ctx.left + std::max(60, ctx.width);
    target.bottom = ctx.top + std::max(50, ctx.height);
    opacity = std::clamp(ctx.opacity, 0, 100);
    return true;
}

bool WindowDockManager::apply_direct_transparency(DockedState& st, int opacity_percent, bool click_through) {
    LONG_PTR ex = GetWindowLongPtrW(st.handle, GWL_EXSTYLE);
    LONG_PTR next = ex | WS_EX_LAYERED;
    if (click_through) next |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    else next &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    if (next != ex) SetWindowLongPtrW(st.handle, GWL_EXSTYLE, next);

    BYTE alpha = opacity_percent <= 0
        ? static_cast<BYTE>(1)
        : static_cast<BYTE>(std::clamp<int>(static_cast<int>(std::lround(opacity_percent * 2.55)), 2, 255));
    if (SetLayeredWindowAttributes(st.handle, 0, alpha, LWA_ALPHA)) {
        st.is_direct_layered_applied = true;
        return true;
    }
    return false;
}

void WindowDockManager::restore_direct_transparency(DockedState& st) {
    if (!st.is_direct_layered_applied) return;
    st.is_direct_layered_applied = false;
    if (!IsWindow(st.handle)) return;
    SetLayeredWindowAttributes(st.handle, 0, 255, LWA_ALPHA);
    LONG_PTR ex = GetWindowLongPtrW(st.handle, GWL_EXSTYLE);
    ex &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    if (!st.had_layered_style) ex &= ~WS_EX_LAYERED;
    SetWindowLongPtrW(st.handle, GWL_EXSTYLE, ex);
}

void WindowDockManager::lock_native_resize(DockedState& st) {
    if (!IsWindow(st.handle)) return;
    LONG_PTR cur = GetWindowLongPtrW(st.handle, GWL_STYLE);
    LONG_PTR locked = cur & ~(WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
    if (locked != cur) {
        SetWindowLongPtrW(st.handle, GWL_STYLE, locked);
        SetWindowPos(st.handle, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    st.is_native_resize_locked = true;

    HMENU hmenu = GetSystemMenu(st.handle, FALSE);
    if (hmenu) {
        if (!st.is_system_menu_locked) {
            st.orig_move_state = GetMenuState(hmenu, SC_MOVE, MF_BYCOMMAND);
            st.orig_size_state = GetMenuState(hmenu, SC_SIZE, MF_BYCOMMAND);
            st.orig_max_state = GetMenuState(hmenu, SC_MAXIMIZE, MF_BYCOMMAND);
            st.orig_min_state = GetMenuState(hmenu, SC_MINIMIZE, MF_BYCOMMAND);
            st.is_system_menu_locked = true;
        }
        constexpr UINT dis = MF_BYCOMMAND | MF_GRAYED | MF_DISABLED;
        EnableMenuItem(hmenu, SC_MOVE, dis);
        EnableMenuItem(hmenu, SC_SIZE, dis);
        EnableMenuItem(hmenu, SC_MAXIMIZE, dis);
        EnableMenuItem(hmenu, SC_MINIMIZE, dis);
    }
}

void WindowDockManager::restore_native_resize(DockedState& st) {
    if (!IsWindow(st.handle)) return;
    if (st.is_native_resize_locked) {
        st.is_native_resize_locked = false;
        LONG_PTR cur = GetWindowLongPtrW(st.handle, GWL_STYLE);
        LONG_PTR mask = st.original_style & (WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
        SetWindowLongPtrW(st.handle, GWL_STYLE, cur | mask);
        SetWindowPos(st.handle, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS);
    }
    if (st.is_system_menu_locked) {
        st.is_system_menu_locked = false;
        HMENU hmenu = GetSystemMenu(st.handle, FALSE);
        if (hmenu) {
            auto restore_item = [&](UINT cmd, UINT orig) {
                if (orig == UINT_MAX) return;
                bool was_dis = (orig & (MF_GRAYED | MF_DISABLED)) != 0;
                EnableMenuItem(hmenu, cmd, MF_BYCOMMAND | (was_dis ? (MF_GRAYED | MF_DISABLED) : MF_ENABLED));
            };
            restore_item(SC_MOVE, st.orig_move_state);
            restore_item(SC_SIZE, st.orig_size_state);
            restore_item(SC_MAXIMIZE, st.orig_max_state);
            restore_item(SC_MINIMIZE, st.orig_min_state);
        }
    }
}

void WindowDockManager::refresh_shadow_margins(DockedState& st) {
    if (st.is_region_clipped || !IsWindow(st.handle)) return;
    RECT win_rc{}, ext_rc{};
    if (GetWindowRect(st.handle, &win_rc) &&
        SUCCEEDED(DwmGetWindowAttribute(st.handle, DWMWA_EXTENDED_FRAME_BOUNDS, &ext_rc, sizeof(ext_rc)))) {
        st.shadow_left = std::clamp<int>(ext_rc.left - win_rc.left, 0, 16);
        st.shadow_top = std::clamp<int>(ext_rc.top - win_rc.top, 0, 16);
        st.shadow_right = std::clamp<int>(win_rc.right - ext_rc.right, 0, 16);
        st.shadow_bottom = std::clamp<int>(win_rc.bottom - ext_rc.bottom, 0, 16);
        st.has_cached_shadows = true;
    }
}

RECT WindowDockManager::compensate_shadow_margins(DockedState& st, const RECT& target) {
    if (!st.has_cached_shadows && !st.is_region_clipped) refresh_shadow_margins(st);
    if (st.has_cached_shadows) {
        return {
            target.left - st.shadow_left,
            target.top - st.shadow_top,
            target.right + st.shadow_right,
            target.bottom + st.shadow_bottom
        };
    }
    return target;
}

RECT WindowDockManager::get_unclipped_visible_rect(const DockedState& st) const {
    RECT wr{};
    if (GetWindowRect(st.handle, &wr)) {
        if (st.has_cached_shadows) {
            return { wr.left + st.shadow_left, wr.top + st.shadow_top, wr.right - st.shadow_right, wr.bottom - st.shadow_bottom };
        }
        return wr;
    }
    return get_visible_rect(st.handle);
}

RECT WindowDockManager::get_visible_rect(HWND hwnd) const {
    RECT ext{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext)))) return ext;
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    return wr;
}

bool WindowDockManager::apply_clip_region(DockedState& st, const RECT& cell) {
    RECT wr{};
    if (!IsWindow(st.handle) || !GetWindowRect(st.handle, &wr)) return false;
    // Never clip if the window hasn't overlapped the target cell (prevents 1x1 invisible clips!)
    int r_rel = cell.right - wr.left;
    int b_rel = cell.bottom - wr.top;
    int l = std::max<int>(0, cell.left - wr.left);
    int t = std::max<int>(0, cell.top - wr.top);
    if (r_rel - l < 24 || b_rel - t < 24) return false;
    HRGN rgn = CreateRectRgn(l, t, r_rel, b_rel);
    if (!rgn) return false;
    if (SetWindowRgn(st.handle, rgn, TRUE) == 0) {
        DeleteObject(rgn);
        return false;
    }
    st.is_region_clipped = true;
    return true;
}

void WindowDockManager::clear_clip_region(DockedState& st) {
    if (!st.is_region_clipped) return;
    st.is_region_clipped = false;
    if (IsWindow(st.handle)) SetWindowRgn(st.handle, nullptr, TRUE);
}

bool WindowDockManager::is_borderless_fullscreen(const DockedState& st, const RECT& cur_rc) const {
    if (IsZoomed(st.handle) || now_seconds() < st.just_restored_until) return false;
    LONG_PTR style = GetWindowLongPtrW(st.handle, GWL_STYLE);
    bool has_caption = (style & WS_CAPTION) == WS_CAPTION;
    auto mon = monitors_.from_rect(cur_rc);
    int mw = mon.bounds.right - mon.bounds.left;
    int mh = mon.bounds.bottom - mon.bounds.top;
    int cw = cur_rc.right - cur_rc.left;
    int ch = cur_rc.bottom - cur_rc.top;
    bool covers = cw >= mw - 12 && ch >= mh - 12;

    if (st.originally_had_caption && !has_caption) return true;
    if (!has_caption && (covers || st.is_fullscreen_confined)) return true;
    if (covers && st.has_last_rect) {
        int cell_w = st.last_target_rect.right - st.last_target_rect.left;
        int cell_h = st.last_target_rect.bottom - st.last_target_rect.top;
        if (cell_w < mw - 24 || cell_h < mh - 24) return true;
    }
    return false;
}

bool WindowDockManager::rect_changed(bool has_prev, const RECT& prev, const RECT& cur) {
    if (!has_prev) return true;
    return prev.left != cur.left ||
           prev.top != cur.top ||
           prev.right != cur.right ||
           prev.bottom != cur.bottom;
}

} // namespace overgrid
