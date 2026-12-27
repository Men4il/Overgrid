#pragma once

#include "core/models.hpp"
#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "plugins/plugin_manager.hpp"
#include "render/dcomp_window.hpp"
#include "render/plugin_draw_bridge.hpp"
#include <functional>
#include <string>
#include <vector>

namespace overgrid {

enum class DockTab { None, Board, Settings, Plugins, PluginTab };
enum class SettingsPage { Main, Hotkeys, Toggles, Appearance };
enum class HotkeyRecordTarget { None, ToggleOverlay, CaptureWindow, DragModifier, ControlsModifier };

/// Compact GPU DirectComposition configuration hub bar & 3-section drawer.
/// Sized tightly to its active bounds (NOT full-screen) and uses a dedicated 4px Win32
/// edge-trigger window for zero-polling auto-hide on all 4 screen edges!
class DockBarWindow final : public DCompWindow {
public:
    struct Callbacks {
        std::function<void()> on_add_tile;
        std::function<void()> on_toggle_autohide;
        std::function<void()> on_hide_overlay;
        std::function<void()> on_exit_app;
        std::function<void(const std::string& board_id)> on_switch_board;
        std::function<void()> on_new_board;
        std::function<void()> on_rename_board;
        std::function<void()> on_duplicate_board;
        std::function<void()> on_delete_board;
        std::function<void()> on_toggle_board_mode;
        std::function<void(int cols, int rows)> on_apply_grid_size;
        std::function<void()> on_reset_grid_weights;
        std::function<void()> on_toggle_anchor_default;
        std::function<void()> on_bring_all_in_screen;
        std::function<void(int opacity)> on_global_opacity_changed;
        std::function<void(const std::string& tile_id, bool vis, std::optional<int> op)> on_tile_visibility_changed;
        std::function<void(int monitor_idx)> on_monitor_changed;
        std::function<void(DockEdge edge)> on_dock_edge_changed;
        std::function<void(bool show_dots)> on_toggle_dots;
        std::function<void(bool sync_drag)> on_toggle_sync_window_drag;
        std::function<void(bool auto_update)> on_toggle_auto_update;
        std::function<void()> on_check_updates_now;
        std::function<void(TileControlsDisplayMode mode)> on_tile_controls_mode_changed;
        std::function<void(NotificationDisplayMode mode)> on_notification_mode_changed;
        std::function<void()> on_test_notification;
        std::function<void()> on_open_plugin_manager;
        std::function<void()> on_open_plugin_catalog;
        std::function<void()> on_reset_all_plugins;
        std::function<void(HotkeyRecordTarget target, uint32_t mods, uint32_t vk, const std::string& display)> on_hotkey_recorded;
        std::function<void(bool visible)> on_visibility_changed;
    };

    DockBarWindow(GpuContext& gpu, OverlayConfig& cfg, MonitorCache& monitors,
                  ThemePalette& theme, PluginManager& plugins, Callbacks cb);
    ~DockBarWindow() override;

    bool create(HINSTANCE hinst);
    void update_placement(bool overlay_open);
    void close_drawer();
    bool is_drawer_open() const { return active_tab_ != DockTab::None; }
    bool is_recording_hotkey() const { return record_target_ != HotkeyRecordTarget::None; }
    bool is_typing_search() const { return search_focused_; }
    void cancel_hotkey_recording();
    bool contains_screen_point(int sx, int sy) const;
    bool contains_screen_point_halo(int sx, int sy, int halo_px) const;
    void set_status_hint(const std::string& hint) { status_hint_ = hint; invalidate(); }

    HWND edge_trigger_hwnd() const { return edge_trigger_hwnd_; }
    void on_global_mouse_move(int sx, int sy);
    void on_autohide_toggled();

    bool tick(double now_sec);
    bool is_animating() const { return reveal_anim_active_ || drawer_anim_active_ || tab_anim_active_ || plugin_drawer_anim_requested_; }
    bool is_auto_revealed() const { return auto_revealed_; }

    void raise_above_all();
    void evict_cached_image(uint64_t key) { plugin_draw_cache_.evict_bitmap(key); }
    void clear_plugin_cache() { plugin_draw_cache_.clear_bitmaps(); }
    void close_plugin_tab_if_owned_by(const std::string& plugin_id);

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    struct ClickRegion {
        RectF rect;
        std::function<void()> on_click;
        std::string id;
    };

    struct SliderRegion {
        RectF rect;
        std::string tile_id; // empty = global hidden opacity
    };

    static LRESULT CALLBACK trigger_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    void create_edge_trigger(HINSTANCE hinst);
    void update_edge_trigger_bounds();
    bool is_at_screen_edge(int sx, int sy) const;
    void reveal_auto_hidden();
    void schedule_auto_hide_check();
    void cancel_auto_hide_check();
    void start_reveal_anim(bool target_visible, bool immediate = false);
    void start_drawer_anim(DockTab target_tab, bool immediate = false, const std::string& plugin_tab_id = "");
    void set_settings_page(SettingsPage page);
    void compute_window_rect(int& x, int& y, int& w, int& h);
    float settings_drawer_height() const;
    void handle_hotkey_keydown(WPARAM vk);
    int hit_test_hover_key(PointF pt) const;
    bool dispatch_plugin_tab_pointer(OvergridPointerEventKind kind, OvergridMouseButton btn,
                                     float lx, float ly, uint32_t buttons_down);
    bool dispatch_plugin_tab_wheel(float lx, float ly, float dx, float dy);
    bool dispatch_plugin_tab_key(OvergridKeyEventKind kind, uint32_t vk, uint32_t codepoint, bool is_repeat);

    OverlayConfig& cfg_;
    MonitorCache& monitors_;
    ThemePalette& theme_;
    PluginManager& plugins_;
    Callbacks cb_;

    MonitorInfo cur_mon_{};
    HWND edge_trigger_hwnd_ = nullptr;
    bool overlay_open_ = true;
    bool auto_revealed_ = true;
    bool hide_timer_armed_ = false;
    bool reveal_posted_ = false;
    DockTab active_tab_ = DockTab::None;
    DockTab rendered_tab_ = DockTab::None;
    std::string active_plugin_tab_id_;
    std::string rendered_plugin_tab_id_;
    RectF plugin_drawer_rect_{};
    bool plugin_drawer_anim_requested_ = false;
    bool plugin_drawer_focused_ = false;
    OvergridCursorKind plugin_drawer_cursor_ = OVERGRID_CURSOR_ARROW;
    PluginDrawCache plugin_draw_cache_;
    HotkeyRecordTarget record_target_ = HotkeyRecordTarget::None;
    SettingsPage settings_page_ = SettingsPage::Main;
    std::wstring hotkey_search_;
    bool search_focused_ = false;
    RectF search_input_rect_{};
    int hotkey_scroll_ = 0;
    std::string status_hint_;

    // Smooth GPU animation states (0% CPU when idle)
    bool reveal_anim_active_ = false;
    double reveal_anim_start_ = 0.0;
    float reveal_from_ = 1.0f;
    float reveal_to_ = 1.0f;
    float reveal_t_ = 1.0f;

    bool drawer_anim_active_ = false;
    double drawer_anim_start_ = 0.0;
    float drawer_from_ = 0.0f;
    float drawer_to_ = 0.0f;
    float drawer_t_ = 0.0f;

    bool tab_anim_active_ = false;
    double tab_anim_start_ = 0.0;
    float tab_t_ = 1.0f;

    int pending_cols_ = 6;
    int pending_rows_ = 2;
    int per_tile_scroll_ = 0;

    PointF mouse_dip_{ -1000, -1000 };
    int last_hover_key_ = -1;
    bool tracking_mouse_ = false;
    bool dragging_slider_ = false;
    std::string dragging_slider_tile_;

    std::vector<ClickRegion> click_regions_;
    std::vector<SliderRegion> slider_regions_;

    static constexpr UINT_PTR kAutoHideTimerId = 4101;
    static constexpr UINT kMsgEdgeReveal = WM_APP + 201;
    static constexpr UINT kMsgEdgeArmHide = WM_APP + 202;
    static constexpr UINT kMsgEdgeCancelHide = WM_APP + 203;
};

} // namespace overgrid
