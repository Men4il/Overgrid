#pragma once

#include "core/models.hpp"
#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "render/dcomp_window.hpp"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace overgrid {

enum TileResizeEdges : uint32_t {
    EDGE_NONE   = 0,
    EDGE_LEFT   = 1,
    EDGE_RIGHT  = 2,
    EDGE_TOP    = 4,
    EDGE_BOTTOM = 8
};

struct TileChromeItem {
    std::string tile_id;
    std::string title;
    RectF rect_dip; // In monitor-local DIPs
    int z_index = 0;
    bool is_drag_highlighted = false;
    bool drag_preview_ghost = false;
};

/// SINGLE unified GPU DirectComposition window for ALL tiles' perimeter resize handles
/// and top-right ⚙ / ✕ capsules! Replaces N separate WPF TileFloatingControlsWindow instances.
/// Uses custom WM_NCHITTEST so the interior of every docked application stays 100% click-through!
class TileChromeWindow final : public DCompWindow {
public:
    struct Callbacks {
        std::function<void(const std::string& tile_id, POINT anchor_screen_px)> on_gear_click;
        std::function<void(const std::string& tile_id)> on_close_click;
        std::function<void(const std::string& tile_id, uint32_t edges)> on_resize_start;
        std::function<void(const std::string& tile_id, uint32_t edges, int dx_px, int dy_px)> on_resize_delta;
        std::function<void()> on_resize_end;
    };

    TileChromeWindow(GpuContext& gpu, const ThemePalette& theme, Callbacks cb);

    bool create(HINSTANCE hinst);
    void position_on_monitor(const MonitorInfo& mon);
    void set_items(std::vector<TileChromeItem> items);
    void set_alt_held(bool alt_held);
    void set_controls_mode(TileControlsDisplayMode mode);
    void on_global_mouse_move(int sx, int sy);

    bool tick(double now_sec);
    bool is_animating() const { return animating_; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    static constexpr UINT kMsgSyncHover = WM_APP + 301;

    enum class HitKind { None, ResizeEdge, GearBtn, CloseBtn };

    struct HitResult {
        HitKind kind = HitKind::None;
        std::string tile_id;
        uint32_t edges = EDGE_NONE;
        RectF pill_rect;
        RectF btn_rect;

        bool same_target(const HitResult& o) const {
            return kind == o.kind && tile_id == o.tile_id && edges == o.edges;
        }
    };

    static constexpr float kEdgeThickness = 8.0f;
    static constexpr float kCornerSize = 14.0f;

    RectF pill_rect_for(const RectF& tile_r) const;
    RectF gear_rect_for(const RectF& pill) const;
    RectF close_rect_for(const RectF& pill) const;
    bool is_pill_visible_for(const std::string& tile_id) const;
    std::string tile_at_dip(float x, float y) const;
    HitResult hit_test_dip(float x, float y) const;
    HCURSOR cursor_for_hit(const HitResult& hit) const;
    void update_hover_from_screen_point(int sx, int sy, bool post_wake);
    void update_hit_region();

    struct TileAnimState {
        float pill_alpha = 0.0f;
        float edge_alpha = 0.0f;
        float drag_alpha = 0.0f;
        uint32_t last_edges = EDGE_NONE;
    };

    const ThemePalette& theme_;
    Callbacks cb_;
    MonitorInfo monitor_{};
    std::vector<TileChromeItem> items_;
    std::unordered_map<std::string, TileAnimState> anim_states_;
    bool animating_ = false;
    double last_tick_sec_ = 0.0;
    bool alt_held_ = false;
    TileControlsDisplayMode controls_mode_ = TileControlsDisplayMode::AltHovered;
    std::string hovered_tile_id_;
    bool wake_posted_ = false;
    bool region_is_full_ = false;
    bool region_is_empty_for_drag_ = false;

    HitResult hover_;
    bool is_resizing_ = false;
    std::string resize_tile_id_;
    uint32_t resize_edges_ = EDGE_NONE;
    POINT resize_start_cursor_{};
    bool tracking_mouse_ = false;
};

} // namespace overgrid
