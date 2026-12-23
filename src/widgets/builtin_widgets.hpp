#pragma once

#include "core/models.hpp"
#include "core/theme.hpp"
#include "render/gpu_context.hpp"
#include "widgets/core_audio.hpp"
#include <functional>
#include <string>
#include <unordered_map>

namespace overgrid {

struct TimerRuntime {
    bool is_countdown = false;
    bool is_running = false;
    bool finished_flash = false;
    double elapsed_sec = 0.0;
    double remaining_sec = 300.0;
    double last_tick_sec = 0.0;
};

/// Manages rendering and interaction for built-in Media, Notes, and Timer widgets.
class BuiltinWidgets {
public:
    struct Callbacks {
        std::function<void()> on_save_requested;
        std::function<void(const std::string& title, const std::string& msg)> on_notify;
        std::function<void()> on_redraw;
    };

    BuiltinWidgets(CoreAudioController& audio, Callbacks cb);

    void render_media(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                      const TileItem& tile, RectF r, PointF mouse_dip, float alpha);

    void render_timer(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                      const TileItem& tile, RectF r, PointF mouse_dip, float alpha);

    void render_notes_chrome(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                             const TileItem& tile, RectF r, bool has_native_edit, float alpha);

    bool handle_mouse_down(TileItem& tile, RectF r, PointF mouse_dip);
    bool handle_mouse_move(TileItem& tile, RectF r, PointF mouse_dip);
    void handle_mouse_up();
    int hit_test_hover_id(const TileItem& tile, RectF r, PointF mouse_dip) const;

    // Returns true if any timer is running and needs periodic redraw
    bool tick_timers(BoardConfig& board);
    bool has_running_timers() const;

    void remove_tile(const std::string& tile_id) { timers_.erase(tile_id); }

private:
    TimerRuntime& get_timer(const TileItem& tile);
    RectF media_slider_rect(RectF r) const;

    CoreAudioController& audio_;
    Callbacks cb_;
    std::unordered_map<std::string, TimerRuntime> timers_;
    std::string dragging_volume_tile_;
};

} // namespace overgrid
