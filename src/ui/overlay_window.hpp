#pragma once

#include "core/models.hpp"
#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "plugins/plugin_manager.hpp"
#include "render/dcomp_window.hpp"
#include "widgets/builtin_widgets.hpp"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace overgrid {

/// Full-monitor GPU DirectComposition window hosting backdrop, cached dot-grid,
/// dynamic 1..10x1..10 splitters, empty cell slots, free board canvas, built-in widgets,
/// and native plugin widgets. Zero WPF/AllowsTransparency overhead!
class OverlayWindow final : public DCompWindow {
public:
    struct Callbacks {
        std::function<void(int row, int col)> on_empty_cell_click;
        std::function<void(float free_x, float free_y)> on_board_double_click;
        std::function<void()> on_backdrop_click;
        std::function<void()> on_overlay_activated;
        std::function<void(const std::string& tile_id)> on_rebind_window_click;
        std::function<void()> on_splitter_dragged;
        std::function<void()> on_splitter_drag_end;
        std::function<void()> on_notes_changed;
        std::function<void()> on_display_changed;
        std::function<void(int hotkey_id)> on_hotkey;
        std::function<void(UINT tray_msg)> on_tray_event;
        std::function<void()> on_audio_changed;
        std::function<void()> on_drag_move_tick;
        std::function<void()> on_global_mouse_move_tick;
        std::function<void()> on_update_event;
        std::function<void()> on_plugin_store_event;
        std::function<void()> on_deferred_startup;
        std::function<void(const std::string& uri)> on_uri_received;
        std::function<void(WPARAM vk)> on_key_down;
        std::function<void()> on_sync_zorder;
        std::function<void()> on_session_ending;
    };

    static constexpr UINT kMsgTray = WM_APP + 101;
    static constexpr UINT kMsgAudioChanged = WM_APP + 102;
    static constexpr UINT kMsgClearHover = WM_APP + 103;
    static constexpr UINT kMsgDragMove = WM_APP + 104;
    static constexpr UINT kMsgGlobalMouseMove = WM_APP + 105;
    static constexpr UINT kMsgUpdateEvent = WM_APP + 106;
    static constexpr UINT kMsgDeferredStartup = WM_APP + 107;
    static constexpr UINT kMsgPluginStoreEvent = WM_APP + 108;
    static constexpr UINT kMsgSyncZOrder = WM_APP + 109;

    OverlayWindow(GpuContext& gpu, OverlayConfig& cfg, ThemePalette& theme,
                  PluginManager& plugins, BuiltinWidgets& widgets, Callbacks cb);
    ~OverlayWindow() override;

    bool create(HINSTANCE hinst);
    void position_on_monitor(const MonitorInfo& mon);
    void set_overlay_open(bool open, bool immediate = false);
    void on_global_mouse_move(int sx, int sy);
    void set_drag_tile(const std::string& tile_id, bool live_drag = false) {
        drag_tile_id_ = tile_id;
        drag_is_live_ = live_drag;
        invalidate();
    }
    void set_edge_indicator_visible(bool vis) {
        if (show_edge_indicator_ != vis) {
            show_edge_indicator_ = vis;
            edge_ind_anim_ = true;
            invalidate();
        }
    }

    RectF workspace_rect_dip() const;
    GridGeometry current_grid_geometry() const;
    RectF compute_tile_rect_dip(const TileItem& tile) const;
    RECT tile_rect_screen_px(const TileItem& tile) const;

    // Syncs native Win32 EDIT child controls for NotesWidget tiles
    void sync_notes_editors();

    // Advances open/close transition animation; returns true while still animating
    bool tick_animation(double now_sec);
    bool is_animating() const { return open_anim_.active || edge_ind_anim_; }
    float transition_progress() const { return open_anim_.value; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    uint64_t compute_hover_sig(PointF pt) const;

    OverlayConfig& cfg_;
    ThemePalette& theme_;
    PluginManager& plugins_;
    BuiltinWidgets& widgets_;
    Callbacks cb_;

    HINSTANCE hinst_ = nullptr;
    MonitorInfo monitor_{};
    bool is_open_ = true;
    bool show_edge_indicator_ = false;
    std::string drag_tile_id_;
    bool drag_is_live_ = false;

    // Open/close transition animation state (C1-continuous interruptible spring)
    SpringAnim open_anim_{ 1.0f, 0.0f, 1.0f, 22.0f, 0.0, false };
    bool edge_ind_anim_ = false;
    float edge_ind_alpha_ = 0.0f;
    double last_tick_sec_ = 0.0;

    // Interactive state
    PointF mouse_dip_{ -1000, -1000 };
    uint64_t last_hover_sig_ = 0;
    bool tracking_mouse_ = false;
    bool hover_clear_posted_ = false;
    int drag_v_splitter_ = -1;
    int drag_h_splitter_ = -1;
    double drag_weight_a_ = 1.0;
    double drag_weight_b_ = 1.0;
    float drag_split_start_pos_ = 0.0f;
    float drag_split_span_px_ = 100.0f;
};

} // namespace overgrid
