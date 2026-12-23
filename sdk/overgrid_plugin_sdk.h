#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OVERGRID_PLUGIN_ABI_VERSION 3
#define OVERGRID_PLUGIN_ABI_VERSION_V4 4

typedef enum OvergridDockEdge {
    OVERGRID_DOCK_TOP = 0,
    OVERGRID_DOCK_BOTTOM = 1,
    OVERGRID_DOCK_LEFT = 2,
    OVERGRID_DOCK_RIGHT = 3
} OvergridDockEdge;

typedef enum OvergridHookKind {
    OVERGRID_HOOK_OVERLAY_TOGGLING = 0,
    OVERGRID_HOOK_TILE_MOVING = 1,
    OVERGRID_HOOK_TILE_RESIZING = 2,
    OVERGRID_HOOK_WINDOW_DOCKING = 3,
    OVERGRID_HOOK_WINDOW_POSITIONING = 4,
    OVERGRID_HOOK_BOARD_SWITCHING = 5,
    OVERGRID_HOOK_DOCKBAR_VISIBILITY = 6
} OvergridHookKind;

typedef struct OvergridTileSnapshot {
    const char* id;
    const char* title;
    const char* kind;
    const char* plugin_widget_type_id;
    int is_free_positioned;
    int anchor_to_screen;
    double x;
    double y;
    double width;
    double height;
    uintptr_t window_handle;
    const char* process_name;
} OvergridTileSnapshot;

typedef struct OvergridOverlayToggleCtx {
    int target_open;
    int hidden_opacity;
    int cancel;
} OvergridOverlayToggleCtx;

typedef struct OvergridTileMoveCtx {
    OvergridTileSnapshot tile;
    double proposed_x;
    double proposed_y;
    int anchor_to_screen;
    int cancel;
} OvergridTileMoveCtx;

typedef struct OvergridTileResizeCtx {
    OvergridTileSnapshot tile;
    double proposed_width;
    double proposed_height;
    int is_shift_pressed;
    int cancel;
} OvergridTileResizeCtx;

typedef struct OvergridWindowDockCtx {
    OvergridTileSnapshot tile;
    uintptr_t window_handle;
    const char* process_name;
    const char* title;
    int cancel;
} OvergridWindowDockCtx;

typedef struct OvergridWindowPosCtx {
    OvergridTileSnapshot tile;
    uintptr_t window_handle;
    int left;
    int top;
    int width;
    int height;
    int is_fullscreen;
    int opacity;
    int cancel;
} OvergridWindowPosCtx;

typedef struct OvergridBoardSwitchCtx {
    const char* from_board_id;
    const char* to_board_id;
    int cancel;
} OvergridBoardSwitchCtx;

typedef struct OvergridDockBarVisCtx {
    int is_visible;
    OvergridDockEdge edge;
    int cancel;
} OvergridDockBarVisCtx;

typedef void (*OvergridHookFn)(void* ctx_struct, void* user_data);

// Widget rendering context (abstracts Direct2D drawing for plugins with zero D2D boilerplate)
typedef struct OvergridDrawApi {
    void* internal_ctx;
    void (*fill_rounded_rect)(void* ctx, float x, float y, float w, float h, float r, uint32_t argb);
    void (*stroke_rounded_rect)(void* ctx, float x, float y, float w, float h, float r, float thickness, uint32_t argb);
    void (*draw_text)(void* ctx, const char* utf8_text, float x, float y, float w, float h,
                      float font_size, int bold, int monospace, int center_h, int center_v, uint32_t argb);
    uint32_t (*get_theme_color)(void* ctx, const char* token_name);

    // v3.1 extended primitives & live hover/animation context (appended for ABI compatibility)
    float hover_x;   // Local DIP cursor X (-10000 when cursor is outside)
    float hover_y;   // Local DIP cursor Y (-10000 when cursor is outside)
    double now_sec;  // High-precision monotonic clock in seconds
    void (*request_anim_frame)(void* ctx);
    void (*draw_line)(void* ctx, float x1, float y1, float x2, float y2, float thickness, uint32_t argb);
    void (*fill_circle)(void* ctx, float cx, float cy, float r, uint32_t argb);
    void (*stroke_circle)(void* ctx, float cx, float cy, float r, float thickness, uint32_t argb);
    void (*fill_polygon)(void* ctx, const float* xy_points, int count, uint32_t argb);
    void (*fill_gradient_rounded_rect)(void* ctx, float x, float y, float w, float h, float r,
                                       uint32_t argb_start, uint32_t argb_end, int horizontal);
    void (*draw_bgra_image)(void* ctx, uint64_t cache_key, const uint8_t* bgra, int img_w, int img_h,
                            float x, float y, float w, float h, float corner_radius, float opacity);
} OvergridDrawApi;

typedef void (*OvergridDockIconRenderFn)(
    float width,
    float height,
    int is_active,
    int is_hovered,
    const OvergridDrawApi* draw,
    void* user_data);

typedef void (*OvergridDockDrawerRenderFn)(
    float width,
    float height,
    const OvergridDrawApi* draw,
    void* user_data);

typedef int (*OvergridDockDrawerClickFn)(
    float local_x,
    float local_y,
    float width,
    float height,
    void* user_data);

typedef struct OvergridDockTabDesc {
    const char* id;
    const char* tooltip_utf8;
    float drawer_width;
    float drawer_height;
    OvergridDockIconRenderFn on_render_icon;
    OvergridDockDrawerRenderFn on_render_drawer;
    OvergridDockDrawerClickFn on_click_drawer;
    void* user_data;
} OvergridDockTabDesc;

typedef void (*OvergridWidgetRenderFn)(
    const char* tile_id,
    float width,
    float height,
    const OvergridDrawApi* draw,
    void* user_data);

typedef int (*OvergridWidgetClickFn)(
    const char* tile_id,
    float local_x,
    float local_y,
    float width,
    float height,
    void* user_data);

typedef void (*OvergridTileActionFn)(const OvergridTileSnapshot* tile, void* user_data);
typedef void (*OvergridSimpleActionFn)(void* user_data);

typedef struct OvergridWidgetDesc {
    const char* type_id;
    const char* display_name;
    const char* icon_utf8;
    double default_width;
    double default_height;
    int refresh_interval_ms; // 0 = event-driven only, >0 = periodic redraw (e.g. 1000ms for clock)
    OvergridWidgetRenderFn on_render;
    OvergridWidgetClickFn on_click; // optional
    void* user_data;
} OvergridWidgetDesc;

typedef struct OvergridTileActionDesc {
    const char* id;
    const char* icon_utf8;
    const char* tooltip_utf8;
    int for_windows;
    int for_widgets;
    OvergridTileActionFn on_click;
    void* user_data;
} OvergridTileActionDesc;

typedef struct OvergridHostApi {
    int abi_version;
    void* host_handle;
    const char* plugin_id;
    const char* plugin_data_dir_utf8;

    void (*log_info)(void* host, const char* plugin_id, const char* msg);
    void (*log_error)(void* host, const char* plugin_id, const char* msg);
    void (*show_notification)(void* host, const char* title_utf8, const char* message_utf8, const char* icon_utf8);

    void (*register_hook)(void* host, const char* plugin_id, OvergridHookKind kind, int priority,
                          OvergridHookFn fn, void* user_data);
    void (*register_widget)(void* host, const char* plugin_id, const OvergridWidgetDesc* desc);
    void (*register_dock_badge)(void* host, const char* plugin_id, const char* label_utf8,
                                const char* tooltip_utf8, OvergridSimpleActionFn on_click, void* user_data);
    void (*register_tile_action)(void* host, const char* plugin_id, const OvergridTileActionDesc* desc);
    void (*register_tray_item)(void* host, const char* plugin_id, const char* text_utf8,
                               OvergridSimpleActionFn on_click, void* user_data);
    void (*push_theme_token)(void* host, const char* plugin_id, const char* token_name, const char* hex_argb, int priority);
    void (*request_redraw)(void* host);

    // v3.1 host extensions (appended for ABI compatibility)
    void (*resize_tile)(void* host, const char* tile_id, double width_dip, double height_dip);
    void (*register_dock_tab)(void* host, const char* plugin_id, const OvergridDockTabDesc* desc);
} OvergridHostApi;

// Exported entry points implemented by native plugins:
// __declspec(dllexport) int overgrid_plugin_init(const OvergridHostApi* api);
// __declspec(dllexport) void overgrid_plugin_shutdown(void);
typedef int (*OvergridPluginInitFn)(const OvergridHostApi* api);
typedef void (*OvergridPluginShutdownFn)(void);

#ifdef __cplusplus
}
#endif
