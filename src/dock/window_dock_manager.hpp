#pragma once

#include "core/monitor_cache.hpp"
#include "core/models.hpp"
#include "dock/dwm_thumbnail.hpp"
#include "plugins/hook_pipeline.hpp"
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace overgrid {

/// High-performance event-driven Win32 Window Docking Engine:
/// - Atomic BeginDeferWindowPos + SWP_ASYNCWINDOWPOS batching (zero UI freezes)
/// - Per-PID SetWinEventHook (eliminates 99% system-wide event noise)
/// - Multi-board live HWND parking & instant restoration
/// - Fullscreen confinement, SetWindowRgn clipping, DwmThumbnailHost scaled fallback
/// - Direct WS_EX_LAYERED + LWA_ALPHA + WS_EX_TRANSPARENT HUD mode (0-100% per-tile)
class WindowDockManager {
public:
    struct Callbacks {
        std::function<void(const std::string& tile_id)> on_window_closed;
        std::function<void(const std::string& tile_id)> on_window_activated;
        std::function<void(HWND hwnd)> on_external_foreground_changed;
        std::function<void()> on_needs_zorder_sync;
        std::function<void(const std::string& tile_id, bool scaled)> on_scaled_changed;
        std::function<std::optional<OvergridTileSnapshot>(const std::string& tile_id)> get_tile_snapshot;
        std::function<void()> on_needs_settle;
    };

    WindowDockManager(HINSTANCE hinst, MonitorCache& monitors, HookPipeline& hooks, Callbacks cb);
    ~WindowDockManager();

    void set_top_barrier_hwnd(HWND hwnd) { top_barrier_hwnd_ = hwnd; }
    void set_active_board(const std::string& board_id);

    bool dock_window(const std::string& board_id, const std::string& tile_id,
                     HWND hwnd, const std::string& process_name, const std::string& title);
    void undock_window(const std::string& tile_id);
    void undock_board(const std::string& board_id);
    void undock_all();

    bool is_docked(const std::string& tile_id) const { return docked_.contains(tile_id); }
    bool is_hwnd_docked(HWND hwnd) const;
    bool has_docked_windows() const { return !docked_.empty(); }
    bool is_scaled_preview(const std::string& tile_id) const;
    HWND get_active_docked_handle(const std::string& tile_id) const;
    std::unordered_set<HWND> get_docked_handles() const;

    void sync_all(
        bool is_overlay_open,
        int default_hidden_opacity,
        const std::unordered_map<std::string, RECT>& cell_rects,
        const std::unordered_map<std::string, int>& per_tile_opacities,
        const std::unordered_map<std::string, bool>& per_tile_visible_when_hidden,
        bool force = false,
        bool interactive = false);

    void settle_bounds();
    void enforce_all_bounds();
    bool move_dragged_window_sync(const std::string& tile_id, const RECT& cell_rect);
    std::optional<RECT> get_live_visible_rect(const std::string& tile_id) const;
    void bring_to_front(const std::string& tile_id);
    void check_alive_windows();

private:
    struct DockedState {
        std::string board_id;
        std::string tile_id;
        HWND handle = nullptr;
        DWORD pid = 0;

        RECT original_rect{};
        LONG_PTR original_style = 0;
        LONG_PTR original_ex_style = 0;
        bool was_topmost = false;
        bool had_layered_style = false;
        bool originally_had_caption = false;

        bool is_native_resize_locked = false;
        bool is_system_menu_locked = false;
        UINT orig_move_state = 0;
        UINT orig_size_state = 0;
        UINT orig_max_state = 0;
        UINT orig_min_state = 0;
        bool is_region_clipped = false;

        bool has_cached_shadows = false;
        int shadow_left = 0, shadow_top = 0, shadow_right = 0, shadow_bottom = 0;

        bool is_direct_layered_applied = false;
        bool is_parked_anti_occlusion = false;
        bool is_parked_inactive_board = false;
        bool is_scaled_preview = false;
        bool is_fullscreen_confined = false;

        bool has_last_rect = false;
        RECT last_target_rect{};
        int last_overlay_open = -1;
        int last_opacity = -1;
        bool last_visible_when_hidden = true;
        int cur_tile_hidden_opacity = 35;
        bool cur_tile_visible_when_hidden = true;

        double ignore_events_until = 0.0;
        bool ignore_events_interactive = false;
        double just_restored_until = 0.0;
        double last_hidden_enforce_sec = 0.0;
        double last_native_snap = 0.0;
        int rapid_fight_count = 0;
        double last_fight_check = 0.0;

        std::unique_ptr<DwmThumbnailHost> thumb_host;
    };

    struct PidHookEntry {
        int ref_count = 0;
        HWINEVENTHOOK loc_hook = nullptr;
        HWINEVENTHOOK move_hook = nullptr;
        HWINEVENTHOOK destroy_hook = nullptr;
    };

    static void CALLBACK static_win_event_proc(
        HWINEVENTHOOK hook, DWORD event, HWND hwnd,
        LONG id_object, LONG id_child, DWORD event_thread, DWORD event_time);

    void on_win_event(DWORD event, HWND hwnd, LONG id_object, LONG id_child);

    void add_pid_hook(DWORD pid);
    void release_pid_hook(DWORD pid);

    HWND get_open_insert_after() const;
    void cleanup_entry(const std::string& tile_id, bool restore_window);

    void evaluate_bounds_and_fullscreen(DockedState& st, bool from_hook);
    void snap_to_cell(DockedState& st, bool force_cancel_mode);
    void calibrate_and_enforce_containment(DockedState& st, const RECT& cell_rect, int opacity);
    void enforce_containment(DockedState& st, const RECT& cell_rect, int opacity);
    void apply_fullscreen_clamp(DockedState& st, const RECT& cell_rect, bool allow_dwm_fallback);
    void enter_scaled_preview(DockedState& st, const RECT& rect, int opacity);
    void park_inactive_board(DockedState& st);
    void park_topmost_1px(DockedState& st);

    bool apply_position_hook(DockedState& st, RECT& target, bool is_fs, int& opacity);
    bool apply_direct_transparency(DockedState& st, int opacity_percent, bool click_through);
    void restore_direct_transparency(DockedState& st);

    void lock_native_resize(DockedState& st);
    void restore_native_resize(DockedState& st);
    void refresh_shadow_margins(DockedState& st);
    RECT compensate_shadow_margins(DockedState& st, const RECT& target);
    RECT get_unclipped_visible_rect(const DockedState& st) const;
    RECT get_visible_rect(HWND hwnd) const;
    bool apply_clip_region(DockedState& st, const RECT& cell_rect);
    void clear_clip_region(DockedState& st);
    bool is_borderless_fullscreen(const DockedState& st, const RECT& cur_rect) const;

    static bool rect_changed(bool has_prev, const RECT& prev, const RECT& cur);

    HINSTANCE hinst_ = nullptr;
    MonitorCache& monitors_;
    HookPipeline& hooks_;
    Callbacks cb_;

    std::unordered_map<std::string, std::unique_ptr<DockedState>> docked_;
    std::unordered_map<HWND, DockedState*> by_hwnd_;
    std::unordered_map<DWORD, PidHookEntry> pid_hooks_;
    HWINEVENTHOOK foreground_hook_ = nullptr;

    std::string active_board_id_;
    HWND top_barrier_hwnd_ = nullptr;
    bool is_applying_pos_ = false;
    bool in_win_event_ = false;
    bool current_overlay_open_ = true;
    int current_hidden_opacity_ = 35;

    static WindowDockManager* s_instance_;
};

} // namespace overgrid
