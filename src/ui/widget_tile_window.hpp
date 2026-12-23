#pragma once

#include "core/models.hpp"
#include "core/theme.hpp"
#include "plugins/plugin_manager.hpp"
#include "render/dcomp_window.hpp"
#include "render/plugin_draw_bridge.hpp"
#include "widgets/builtin_widgets.hpp"
#include <functional>
#include <string>

namespace overgrid {

/// Dedicated lightweight DirectComposition window for a single widget tile
/// (MediaWidget, NotesWidget, TimerWidget, PluginWidget).
/// Gives every widget its own top-level HWND so widgets and docked app windows
/// interleave cleanly in true Z-order (newly added or dragged widgets always sit on top!).
class WidgetTileWindow final : public DCompWindow {
public:
    struct Callbacks {
        std::function<void(const std::string& tile_id)> on_activated;
        std::function<void()> on_notes_changed;
        std::function<void()> on_anim_needed;
    };

    WidgetTileWindow(GpuContext& gpu, OverlayConfig& cfg, ThemePalette& theme,
                     PluginManager& plugins, BuiltinWidgets& widgets,
                     std::string tile_id, Callbacks cb);
    ~WidgetTileWindow() override;

    bool create(HINSTANCE hinst);
    void sync_state(int x, int y, int w, int h, float dpi_scale,
                    bool is_open, float alpha, bool is_drag);

    const std::string& tile_id() const { return tile_id_; }
    bool is_animating() const { return plugin_anim_requested_; }
    void tick_animation() {
        if (plugin_anim_requested_) {
            plugin_anim_requested_ = false;
            invalidate();
        }
    }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    void ensure_notes_editor(const TileItem& tile);
    void sync_notes_editor_layout(const TileItem& tile);
    void destroy_notes_editor();
    void render_plugin_widget(ID2D1DeviceContext* dc, const TileItem& tile, RectF r);

    OverlayConfig& cfg_;
    ThemePalette& theme_;
    PluginManager& plugins_;
    BuiltinWidgets& widgets_;
    std::string tile_id_;
    Callbacks cb_;

    HINSTANCE hinst_ = nullptr;
    bool is_open_ = true;
    float alpha_ = 1.0f;
    bool is_drag_ = false;
    int last_x_ = -99999, last_y_ = -99999, last_w_ = 0, last_h_ = 0;

    PointF mouse_dip_{ -10000.0f, -10000.0f };
    int last_hover_id_ = 0;
    bool tracking_mouse_ = false;
    bool plugin_anim_requested_ = false;
    PluginDrawCache plugin_draw_cache_;

    HWND notes_edit_ = nullptr;
    HFONT notes_font_ = nullptr;
    HBRUSH notes_bg_brush_ = nullptr;
    bool suppress_edit_events_ = false;
    static constexpr UINT kNotesCtrlId = 6101;
};

} // namespace overgrid
