#pragma once

#include "render/gpu_context.hpp"
#include "core/theme.hpp"
#include <string_view>

namespace overgrid::ui_draw {

enum class IconId {
    Board,
    Settings,
    Plugins,
    Plus,
    Pin,
    PinOff,
    Hide,
    Power,
    Gear,
    Close,
    Anchor,
    Reset,
    Refresh,
    Play,
    Pause,
    Prev,
    Next,
    VolumeHigh,
    VolumeLow,
    VolumeMute,
    Media,
    Notes,
    Timer,
    Window,
    Bell,
    Trash,
    Edit,
    Copy,
    ArrowUp,
    ArrowDown,
    Folder,
    Upload,
    Monitor,
    Check,
    Search,
    ArrowLeft,
    Keyboard,
    Sliders,
    Appearance
};

// RAII binding of a per-window reusable ID2D1SolidColorBrush (zero COM allocations per primitive)
class ScopedBrushCache {
public:
    ScopedBrushCache(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* brush);
    ~ScopedBrushCache();
    ScopedBrushCache(const ScopedBrushCache&) = delete;
    ScopedBrushCache& operator=(const ScopedBrushCache&) = delete;
private:
    ID2D1DeviceContext* prev_dc_ = nullptr;
    ID2D1SolidColorBrush* prev_brush_ = nullptr;
};

// Lightweight immediate-mode Direct2D drawing helpers (zero XAML/WPF tree overhead)
void fill_rounded_rect(ID2D1DeviceContext* dc, RectF r, float radius, const ColorF& color);
void stroke_rounded_rect(ID2D1DeviceContext* dc, RectF r, float radius, float thickness, const ColorF& color);
void fill_circle(ID2D1DeviceContext* dc, PointF center, float radius, const ColorF& color);

void draw_text(ID2D1DeviceContext* dc, GpuContext& gpu, std::string_view utf8, RectF r,
               float size_dip, const ColorF& color,
               FontStyleKey style = FontStyleKey::Regular,
               DWRITE_TEXT_ALIGNMENT h_align = DWRITE_TEXT_ALIGNMENT_LEADING,
               DWRITE_PARAGRAPH_ALIGNMENT v_align = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
               bool wrap = false);

void draw_icon(ID2D1DeviceContext* dc, IconId icon, RectF box, const ColorF& color, float stroke = 1.75f);

void draw_button(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                 RectF r, std::string_view label, IconId* icon,
                 bool hovered, bool active, bool danger = false, float radius = 10.0f, float font_size = 12.0f);

void draw_checkbox(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                   RectF r, std::string_view label, bool checked, bool hovered);

void draw_slider(ID2D1DeviceContext* dc, const ThemePalette& theme,
                 RectF r, float value_01, bool hovered, bool disabled = false);

// Draws a seamless Caelestia edge-fused shell silhouette with organic concave fillets ("ears")
// that merge smoothly into the screen bezel on any of the 4 edges (Top, Bottom, Left, Right).
void draw_edge_fused_shell(ID2D1DeviceContext* dc, GpuContext& gpu,
                           RectF body, int edge_index, float outer_radius, float ear_radius,
                           const ColorF& fill_color, const ColorF& border_color);

} // namespace overgrid::ui_draw
