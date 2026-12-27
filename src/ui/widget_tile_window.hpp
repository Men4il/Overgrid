#pragma once

#include "core/models.hpp"
#include "core/theme.hpp"
#include "plugins/plugin_manager.hpp"
#include "render/dcomp_window.hpp"
#include "render/plugin_draw_bridge.hpp"
#include "widgets/builtin_widgets.hpp"
#include <functional>
#include <string>
#include <vector>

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
        std::function<void(const std::string& tile_id)> on_escape_unhandled;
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

    // SDK v4 Embedded Surface Slot management
    bool attach_surface(uint64_t surface_id, const std::string& plugin_id, const OvergridSurfaceDesc& desc);
    bool update_surface_rect(uint64_t surface_id, float lx, float ly, float lw, float lh, float corner_radius, bool visible);
    bool detach_surface(uint64_t surface_id);
    void detach_surfaces_for_plugin(const std::string& plugin_id);
    void detach_all_surfaces();
    bool has_surface(uint64_t surface_id) const;

    // SDK v4 Input capture, focus & image cache
    void set_plugin_pointer_capture(bool capture);
    void cancel_pointer_capture();
    void set_plugin_focus(bool focus);
    bool has_plugin_focus() const { return has_widget_focus_; }
    void evict_cached_image(uint64_t key) { plugin_draw_cache_.evict_bitmap(key); }
    void clear_plugin_cache() { plugin_draw_cache_.clear_bitmaps(); }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;
    void on_dcomp_tree_recreated() override;

private:
    struct EmbeddedSurface {
        uint64_t id = 0;
        std::string plugin_id;
        OvergridSurfaceKind kind = OVERGRID_SURFACE_DCOMP_VISUAL;
        bool z_below_widget_ui = true;
        bool pass_input = false;
        bool visible = true;
        bool attached_to_tree = false;
        float local_x = 0.0f;
        float local_y = 0.0f;
        float local_w = 0.0f;
        float local_h = 0.0f;
        float corner_radius = 0.0f;

        ComPtr<IDCompositionVisual> wrapper_visual;
        ComPtr<IDCompositionVisual> child_visual;
        ComPtr<IDXGISwapChain1> swapchain;
        ComPtr<IDCompositionRectangleClip> clip;

        HWND child_hwnd = nullptr;
        HWND prev_parent = nullptr;
        LONG_PTR prev_style = 0;
    };

    void ensure_notes_editor(const TileItem& tile);
    void sync_notes_editor_layout(const TileItem& tile);
    void destroy_notes_editor();
    void render_plugin_widget(ID2D1DeviceContext* dc, const TileItem& tile, RectF r);

    void apply_surface_layout(EmbeddedSurface& s);
    void sync_embedded_surfaces();
    void release_surface_entry(EmbeddedSurface& s);

    bool dispatch_plugin_pointer(OvergridPointerEventKind kind, OvergridMouseButton btn,
                                 float lx, float ly, uint32_t buttons_down);
    bool dispatch_plugin_wheel(float lx, float ly, float dx, float dy);
    int  dispatch_plugin_key(OvergridKeyEventKind kind, uint32_t vk, uint32_t codepoint, bool is_repeat);
    void notify_plugin_focus(bool focused);
    HCURSOR resolve_plugin_cursor() const;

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
    bool pointer_captured_ = false;
    bool has_widget_focus_ = false;
    OvergridCursorKind plugin_cursor_ = OVERGRID_CURSOR_ARROW;
    PluginDrawCache plugin_draw_cache_;
    std::vector<EmbeddedSurface> surfaces_;

    HWND notes_edit_ = nullptr;
    HFONT notes_font_ = nullptr;
    HBRUSH notes_bg_brush_ = nullptr;
    bool suppress_edit_events_ = false;
    static constexpr UINT kNotesCtrlId = 6101;
};

} // namespace overgrid
