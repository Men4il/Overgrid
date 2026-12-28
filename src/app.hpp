#pragma once

#include "core/config_store.hpp"
#include "core/models.hpp"
#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "core/updater.hpp"
#include "dock/global_input_hook.hpp"
#include "dock/window_dock_manager.hpp"
#include "plugins/hook_pipeline.hpp"
#include "plugins/plugin_manager.hpp"
#include "plugins/plugin_store.hpp"
#include "render/gpu_context.hpp"
#include "ui/dock_bar_window.hpp"
#include "ui/overlay_window.hpp"
#include "ui/popups.hpp"
#include "ui/tile_chrome_window.hpp"
#include "ui/toast_window.hpp"
#include "ui/widget_tile_window.hpp"
#include "widgets/builtin_widgets.hpp"
#include "widgets/core_audio.hpp"
#include <windows.h>
#include <shellapi.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace overgrid {

/// Top-level application coordinator owning the GPU pipeline, event-driven message loop,
/// global hotkeys, system tray, multi-board docking, Space+Drag, 8-edge resize, and plugins.
class AppController {
public:
    AppController(HINSTANCE hinst, bool safe_mode, HANDLE activate_event,
                  std::string updated_from_version = {},
                  std::string startup_uri = {});
    ~AppController();

    bool initialize();
    int run_message_loop();
    void shutdown_cleanly(bool from_crash = false);
    const UpdateRelaunchPlan& update_relaunch_plan() const { return update_relaunch_; }

private:
    static constexpr int kHotkeyToggle = 0x9001;
    static constexpr int kHotkeyCapture = 0x9002;
    static constexpr int kPluginHotkeyBase = 0x9100;
    static constexpr UINT_PTR kAnimTimerId = 9001;
    static constexpr UINT_PTR kSafetyAliveTimerId = 9002;
    static constexpr UINT_PTR kWidgetTickTimerId = 9003;
    static constexpr UINT_PTR kDockSettleTimerId = 9004;
    static constexpr UINT_PTR kInteractiveFlushTimerId = 9005;
    static constexpr UINT_PTR kAutoUpdateTimerId = 9006;
    static constexpr UINT_PTR kUpdateApplyTimerId = 9007;
    static constexpr UINT_PTR kPluginAutoUpdateTimerId = 9008;
    static constexpr UINT_PTR kPostSubmitRefreshTimerId = 9009;

    void setup_tray_icon();
    void remove_tray_icon();
    void show_tray_menu();
    void register_hotkeys();
    void unregister_hotkeys();
    bool register_plugin_hotkey(const std::string& plugin_id, const OvergridHotkeyDescV4& desc);
    void unregister_plugin_hotkeys(const std::string& plugin_id);
    void unregister_all_plugin_hotkeys();

    // SDK v4/v5 lifecycle, visibility, focus, popup layer & cleanup helpers
    void notify_plugin_tiles_on_enable(const std::string& plugin_id);
    void cleanup_plugin_runtime_resources(const std::string& plugin_id);
    void sync_plugin_tile_visibility();
    void clear_widget_focus();
    TileItem* find_tile_any_board(const std::string& tile_id, BoardConfig** out_board = nullptr);
    const TileItem* find_tile_any_board(const std::string& tile_id, const BoardConfig** out_board = nullptr) const;
    void set_tile_fullscreen(const std::string& tile_id, bool fullscreen);

    // SDK v5 plugin popup window layer & owner anchor
    static LRESULT CALLBACK popup_owner_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    void create_popup_owner_window();
    void destroy_popup_owner_window();
    bool is_internal_host_hwnd(HWND hwnd) const;
    bool register_plugin_popup(const std::string& plugin_id, HWND popup_hwnd);
    void unregister_plugin_popup(const std::string& plugin_id, HWND popup_hwnd);
    bool is_registered_plugin_popup(HWND hwnd) const;
    bool is_point_in_plugin_popup(int sx, int sy) const;
    bool is_plugin_popup_foreground() const;

    void set_overlay_open(bool open, bool immediate = false);
    void toggle_overlay();
    void capture_focused_window();
    void show_notification(const std::string& title, const std::string& msg, const std::string& icon = "ℹ");
    void trigger_update_check(bool manual);
    void process_update_events();
    void apply_pending_update_and_restart();
    void open_plugin_manager(PluginManagerPopup::Tab tab, const std::string& initial_search = {});
    void trigger_plugin_update_check(bool manual);
    void process_plugin_store_events();
    void handle_overgrid_uri(const std::string& uri);
    void complete_deferred_startup();
    void tick_animations(double now);

    bool is_valid_external_window(HWND hwnd, bool require_app_window = false) const;
    void remember_external_foreground(HWND hwnd);
    HWND find_fallback_external_window() const;
    HWND resolve_restore_foreground_target() const;
    void restore_foreground_window(HWND target);

    void apply_monitor_bounds();
    void sync_all_windows(bool force = false, bool interactive = false);
    void sync_widget_windows(bool interactive = false);
    void invalidate_widget_windows();
    void schedule_dock_settle(UINT delay_ms = 110);
    void raise_top_chrome();
    void sync_tile_chrome();
    void render_dirty_windows();
    void update_animation_timer_state();

    void open_picker_for_cell(int row, int col);
    void open_picker_for_free(std::optional<PointF> pos_dip = std::nullopt);
    void open_rebind_picker(const std::string& tile_id);
    bool add_tile_from_picker(const TilePickerPopup::Result& res, std::optional<std::pair<int, int>> grid_cell, std::optional<PointF> free_pos);
    void remove_tile(const std::string& tile_id);
    void switch_board(const std::string& board_id);
    void bring_all_tiles_in_screen();
    void reset_grid_weights();

    void detach_grid_tile(TileItem& tile, bool preserve_exact = false);
    void clamp_free_position(const TileItem& tile, double raw_x, double raw_y, double w, double h,
                             double& out_x, double& out_y, bool round_coords = true);
    OvergridTileSnapshot build_tile_snapshot(const TileItem& tile) const;
    std::optional<OvergridTileSnapshot> build_tile_snapshot_by_id(const std::string& id) const;

    // Space + Drag callbacks
    bool on_space_drag_start(int sx, int sy);
    void on_space_drag_move(int sx, int sy);
    void process_pending_drag_move();
    void process_pending_global_mouse_move();
    void on_space_drag_end();

    // Unified TileChrome resize callbacks
    void on_resize_start(const std::string& tile_id, uint32_t edges);
    void on_resize_delta(const std::string& tile_id, uint32_t edges, int dx_px, int dy_px);
    void on_resize_end();

    HINSTANCE hinst_ = nullptr;
    bool safe_mode_ = false;
    HANDLE activate_event_ = nullptr;
    std::string updated_from_version_;
    std::string startup_uri_;
    bool is_open_ = true;
    bool shutting_down_ = false;
    bool deferred_startup_done_ = false;
    bool disabled_crashed_plugin_ = false;
    std::string crashed_plugin_id_;
    std::string crashed_plugin_reason_;
    bool anim_timer_running_ = false;
    double last_anim_tick_sec_ = 0.0;
    bool widget_timer_running_ = false;
    UINT watchdog_interval_ms_ = 0;
    int z_counter_ = 60;
    int sticker_cascade_ = 0;

    NOTIFYICONDATAW tray_nid_{};
    bool tray_installed_ = false;

    GpuContext gpu_;
    MonitorCache monitors_;
    ConfigStore config_store_;
    OverlayConfig cfg_;
    ThemePalette theme_;
    HookPipeline hooks_;
    CoreAudioController audio_;

    std::unique_ptr<PluginManager> plugins_;
    std::unique_ptr<PluginStore> plugin_store_;
    std::unique_ptr<BuiltinWidgets> widgets_;
    std::unique_ptr<WindowDockManager> dock_;
    std::unique_ptr<GlobalInputHook> input_hook_;
    std::unique_ptr<AutoUpdater> updater_;

    std::mutex update_ev_mu_;
    std::vector<UpdateEvent> pending_update_events_;
    std::optional<UpdateEvent> ready_update_;
    bool update_download_notified_ = false;
    UpdateRelaunchPlan update_relaunch_;

    std::mutex plugin_store_ev_mu_;
    std::vector<PluginStoreEvent> pending_plugin_store_events_;

    std::unique_ptr<OverlayWindow> overlay_;
    std::unique_ptr<TileChromeWindow> chrome_;
    std::unordered_map<std::string, std::unique_ptr<WidgetTileWindow>> widget_windows_;
    std::unique_ptr<DockBarWindow> dock_bar_;
    std::unique_ptr<ToastWindow> toast_;
    std::unique_ptr<TileBubblePopup> bubble_;
    std::unique_ptr<TilePickerPopup> picker_;
    std::unique_ptr<PluginManagerPopup> plugin_mgr_ui_;
    std::unique_ptr<BoardNamePopup> board_name_ui_;
    std::unique_ptr<ContextMenuPopup> context_menu_;

    // SDK v5 plugin popup layer state (thread-safe registry + invisible TopMost owner anchor)
    struct PluginPopupEntry {
        std::string plugin_id;
        HWND hwnd = nullptr;
    };
    DWORD ui_thread_id_ = 0;
    HWND popup_owner_hwnd_ = nullptr;
    int popup_owner_zorder_unlock_depth_ = 0;
    mutable std::mutex plugin_popups_mu_;
    std::vector<PluginPopupEntry> plugin_popups_;

    // SDK v4 runtime state (surfaces, fullscreen, visibility diff cache, plugin hotkeys)
    struct TileVisCache {
        OvergridTileVisibility vis = OVERGRID_VIS_HIDDEN;
        int hud_opacity = 0;
        int is_click_through = 1;
        bool operator==(const TileVisCache&) const = default;
    };
    struct PluginHotkeyEntry {
        int win_id = 0;
        std::string plugin_id;
        std::string id;
        std::string label;
        uint32_t win_mods = 0;
        uint32_t vk = 0;
        OvergridSimpleActionFn on_trigger = nullptr;
        void* user_data = nullptr;
    };
    uint64_t next_surface_id_ = 1;
    std::unordered_map<uint64_t, std::string> surface_to_tile_;
    std::optional<std::string> fullscreen_tile_id_;
    std::unordered_map<std::string, TileVisCache> last_tile_vis_;
    std::vector<PluginHotkeyEntry> plugin_hotkeys_;
    int next_plugin_hotkey_id_ = kPluginHotkeyBase;

    // Space+Drag state
    std::string drag_tile_id_;
    int drag_start_mx_ = 0, drag_start_my_ = 0;
    int pending_drag_mx_ = 0, pending_drag_my_ = 0;
    double drag_start_x_ = 0.0, drag_start_y_ = 0.0;
    double drag_preview_x_ = 0.0, drag_preview_y_ = 0.0;
    double drag_tile_w_ = 0.0, drag_tile_h_ = 0.0;
    bool drag_moved_ = false;
    bool drag_move_pending_ = false;
    bool drag_move_posted_ = false;
    int pending_hover_mx_ = 0, pending_hover_my_ = 0;
    bool hover_move_pending_ = false;
    bool hover_move_posted_ = false;
    double suppress_fg_z_bump_until_ = 0.0;
    HWND last_external_fg_hwnd_ = nullptr;
    HWND last_external_fg_owner_ = nullptr;

    // Reusable maps for sync_all_windows() (avoids per-frame hash-table allocations during resize/drag)
    std::unordered_map<std::string, RECT> sync_rects_;
    std::unordered_map<std::string, int> sync_opacities_;
    std::unordered_map<std::string, bool> sync_vis_hidden_;

    // 8-edge Resize state
    std::string resize_tile_id_;
    double resize_start_x_ = 0.0, resize_start_y_ = 0.0;
    double resize_start_w_ = 0.0, resize_start_h_ = 0.0;
    double last_interactive_sync_sec_ = 0.0;
    bool pending_interactive_sync_ = false;
    bool interactive_flush_armed_ = false;

    // Snapshot string storage (keeps const char* alive during hook call)
    mutable std::string snap_id_, snap_title_, snap_kind_, snap_pwt_, snap_proc_;
};

} // namespace overgrid
