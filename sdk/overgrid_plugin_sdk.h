#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OVERGRID_PLUGIN_ABI_VERSION 3
#define OVERGRID_PLUGIN_ABI_VERSION_V4 4
#define OVERGRID_PLUGIN_ABI_VERSION_V5 5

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
    OVERGRID_HOOK_DOCKBAR_VISIBILITY = 6,
    OVERGRID_HOOK_GPU_DEVICE_LOST = 7,
    OVERGRID_HOOK_GPU_DEVICE_RESTORED = 8
} OvergridHookKind;

typedef enum OvergridPointerEventKind {
    OVERGRID_POINTER_MOVE = 0,
    OVERGRID_POINTER_DOWN = 1,
    OVERGRID_POINTER_UP = 2,
    OVERGRID_POINTER_DOUBLE_CLICK = 3,
    OVERGRID_POINTER_LEAVE = 4,
    OVERGRID_POINTER_CANCEL = 5
} OvergridPointerEventKind;

typedef enum OvergridMouseButton {
    OVERGRID_BTN_NONE = 0,
    OVERGRID_BTN_LEFT = 1,
    OVERGRID_BTN_RIGHT = 2,
    OVERGRID_BTN_MIDDLE = 3,
    OVERGRID_BTN_X1 = 4,
    OVERGRID_BTN_X2 = 5
} OvergridMouseButton;

typedef enum OvergridModifiers {
    OVERGRID_MOD_NONE = 0,
    OVERGRID_MOD_SHIFT = 1 << 0,
    OVERGRID_MOD_CTRL = 1 << 1,
    OVERGRID_MOD_ALT = 1 << 2,
    OVERGRID_MOD_WIN = 1 << 3
} OvergridModifiers;

typedef struct OvergridPointerEvent {
    OvergridPointerEventKind kind;
    OvergridMouseButton button;
    float local_x;
    float local_y;
    float width;
    float height;
    uint32_t modifiers;
    uint32_t buttons_down;
} OvergridPointerEvent;

typedef enum OvergridKeyEventKind {
    OVERGRID_KEY_DOWN = 0,
    OVERGRID_KEY_UP = 1,
    OVERGRID_KEY_CHAR = 2
} OvergridKeyEventKind;

typedef struct OvergridKeyEvent {
    OvergridKeyEventKind kind;
    uint32_t vk_code;
    uint32_t codepoint;
    uint32_t modifiers;
    int is_repeat;
} OvergridKeyEvent;

typedef enum OvergridCursorKind {
    OVERGRID_CURSOR_ARROW = 0,
    OVERGRID_CURSOR_HAND = 1,
    OVERGRID_CURSOR_IBEAM = 2,
    OVERGRID_CURSOR_SIZE_WE = 3,
    OVERGRID_CURSOR_SIZE_NS = 4,
    OVERGRID_CURSOR_HIDDEN = 5
} OvergridCursorKind;

typedef enum OvergridTileVisibility {
    OVERGRID_VIS_HIDDEN = 0,
    OVERGRID_VIS_OPEN = 1,
    OVERGRID_VIS_HUD = 2,
    OVERGRID_VIS_PARKED_BOARD = 3
} OvergridTileVisibility;

typedef enum OvergridSurfaceKind {
    OVERGRID_SURFACE_DCOMP_VISUAL = 0,
    OVERGRID_SURFACE_DXGI_SWAPCHAIN = 1,
    OVERGRID_SURFACE_CHILD_HWND = 2
} OvergridSurfaceKind;

typedef struct OvergridSurfaceDesc {
    uint32_t struct_size;
    OvergridSurfaceKind kind;
    void* native_handle;
    float local_x;
    float local_y;
    float local_w;
    float local_h;
    float corner_radius;
    int z_below_widget_ui;
    int pass_input_to_surface;
} OvergridSurfaceDesc;

typedef struct OvergridHostEnvV4 {
    uint32_t struct_size;
    int is_overlay_open;
    OvergridDockEdge dock_edge;
    float dpi_scale;
    float safe_zone_right_dip;
    float safe_zone_top_dip;
    int monitor_left;
    int monitor_top;
    int monitor_width;
    int monitor_height;
} OvergridHostEnvV4;

typedef struct OvergridGpuContextV4 {
    uint32_t struct_size;
    void* d3d11_device;
    void* dcomp_device;
    void* dwrite_factory;
} OvergridGpuContextV4;

typedef struct OvergridMenuItemV4 {
    int id;
    const char* label_utf8;
    const char* icon_utf8;
    int is_checked;
    int is_disabled;
    int is_separator;
} OvergridMenuItemV4;

typedef void (*OvergridMenuSelectFn)(int item_id, void* user_data);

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

    // v4 extensions (appended strictly at the end for 100% v3/v3.1 ABI compatibility)
    uint32_t draw_api_version; // 4 for v4

    void (*push_clip_rounded_rect)(void* ctx, float x, float y, float w, float h, float radius);
    void (*pop_clip)(void* ctx);

    void (*draw_bgra_image_rect)(void* ctx, uint64_t cache_key, const uint8_t* bgra,
                                 int img_w, int img_h,
                                 float src_x, float src_y, float src_w, float src_h,
                                 float dst_x, float dst_y, float dst_w, float dst_h,
                                 float corner_radius, float opacity);

    void (*measure_text)(void* ctx, const char* utf8_text, float font_size,
                         int bold, int monospace, float max_width,
                         float* out_width, float* out_height);

    // flags: bit0 = wrap, bit1 = ellipsis, bit2 = tabular_numerals
    void (*draw_text_ex)(void* ctx, const char* utf8_text,
                         float x, float y, float w, float h,
                         float font_size, int bold, int monospace,
                         int align_h, int align_v,
                         int max_lines, uint32_t flags, uint32_t argb);

    void (*set_cursor)(void* ctx, OvergridCursorKind cursor);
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

typedef int (*OvergridWidgetPointerFn)(const char* tile_id, const OvergridPointerEvent* ev, void* user_data);
typedef int (*OvergridWidgetWheelFn)(const char* tile_id, float local_x, float local_y,
                                     float delta_x, float delta_y, uint32_t modifiers, void* user_data);
typedef int (*OvergridWidgetKeyFn)(const char* tile_id, const OvergridKeyEvent* ev, void* user_data);
typedef void (*OvergridWidgetFocusFn)(const char* tile_id, int has_focus, void* user_data);
typedef void (*OvergridWidgetTileCreatedFn)(const char* tile_id, const OvergridTileSnapshot* snap, void* user_data);
typedef void (*OvergridWidgetTileDestroyedFn)(const char* tile_id, void* user_data);
typedef void (*OvergridWidgetVisChangedFn)(const char* tile_id, OvergridTileVisibility vis,
                                           int hud_opacity, int is_click_through, void* user_data);

typedef struct OvergridWidgetDescV4 {
    uint32_t struct_size; // sizeof(OvergridWidgetDescV4)
    OvergridWidgetDesc base;

    OvergridWidgetPointerFn       on_pointer_event;
    OvergridWidgetWheelFn         on_wheel;
    OvergridWidgetKeyFn           on_key_event;
    OvergridWidgetFocusFn         on_focus_changed;
    OvergridWidgetTileCreatedFn   on_tile_created;
    OvergridWidgetTileDestroyedFn on_tile_destroyed;
    OvergridWidgetVisChangedFn    on_tile_visibility_changed;
} OvergridWidgetDescV4;

typedef int (*OvergridDockPointerFn)(const OvergridPointerEvent* ev, void* user_data);
typedef int (*OvergridDockWheelFn)(float local_x, float local_y, float delta_x, float delta_y,
                                   uint32_t modifiers, void* user_data);
typedef int (*OvergridDockKeyFn)(const OvergridKeyEvent* ev, void* user_data);

typedef struct OvergridDockTabDescV4 {
    uint32_t struct_size; // sizeof(OvergridDockTabDescV4)
    OvergridDockTabDesc base;

    OvergridDockPointerFn on_pointer_event;
    OvergridDockWheelFn   on_wheel;
    OvergridDockKeyFn     on_key_event;
} OvergridDockTabDescV4;

typedef struct OvergridHotkeyDescV4 {
    const char* id;
    const char* label_utf8;
    uint32_t default_modifiers; // OvergridModifiers
    uint32_t default_vk;        // Win32 Virtual-Key
    OvergridSimpleActionFn on_trigger;
    void* user_data;
} OvergridHotkeyDescV4;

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

    // v4 host extensions (abi_version >= OVERGRID_PLUGIN_ABI_VERSION_V4)
    void (*register_widget_v4)(void* host, const char* plugin_id, const OvergridWidgetDescV4* desc);
    void (*register_dock_tab_v4)(void* host, const char* plugin_id, const OvergridDockTabDescV4* desc);

    // Embedded GPU / Child HWND surfaces
    uint64_t (*attach_tile_surface)(void* host, const char* plugin_id, const char* tile_id,
                                    const OvergridSurfaceDesc* desc);
    void (*update_tile_surface_rect)(void* host, uint64_t surface_id,
                                     float local_x, float local_y, float local_w, float local_h,
                                     float corner_radius, int visible);
    void (*detach_tile_surface)(void* host, uint64_t surface_id);

    // Input capture & focus
    void (*set_pointer_capture)(void* host, const char* tile_id, int capture);
    void (*request_widget_focus)(void* host, const char* tile_id, int focus);

    // Targeted redraw, fullscreen & queries
    void (*invalidate_tile)(void* host, const char* tile_id);
    void (*set_tile_fullscreen)(void* host, const char* tile_id, int fullscreen);
    int  (*get_host_env)(void* host, OvergridHostEnvV4* out_env);
    int  (*get_tile_snapshot)(void* host, const char* tile_id, OvergridTileSnapshot* out_snap);

    // Per-tile persistent state (JSON in host config.json)
    size_t (*get_tile_state_json)(void* host, const char* plugin_id, const char* tile_id,
                                  char* out_buf, size_t buf_size);
    void   (*set_tile_state_json)(void* host, const char* plugin_id, const char* tile_id,
                                  const char* json_utf8);

    // GPU cache & shared device
    void (*evict_cached_image)(void* host, uint64_t cache_key);
    int  (*get_shared_gpu_context)(void* host, OvergridGpuContextV4* out_gpu);

    // Native themed context menu & global hotkeys
    void (*show_context_menu)(void* host, const char* plugin_id,
                              const char* tile_id, float local_x, float local_y,
                              const OvergridMenuItemV4* items, int count,
                              OvergridMenuSelectFn on_select, void* user_data);
    int  (*register_hotkey)(void* host, const char* plugin_id, const OvergridHotkeyDescV4* desc);

    // v5 host extensions (abi_version >= OVERGRID_PLUGIN_ABI_VERSION_V5)
    // Plugin popup window Z-order management:
    // Registered top-level popup HWNDs (and windows owned by get_popup_owner_hwnd) are kept
    // automatically in the topmost overlay popup layer (above DockBar, tiles, and board backdrop).
    // Calling register_popup_window again on an already-registered HWND raises it to the top of
    // the plugin popup layer. Passing popup_hwnd == NULL to unregister_popup_window unregisters
    // all popups owned by plugin_id.
    int   (*register_popup_window)(void* host, const char* plugin_id, void* popup_hwnd);
    void  (*unregister_popup_window)(void* host, const char* plugin_id, void* popup_hwnd);
    void* (*get_popup_owner_hwnd)(void* host);
} OvergridHostApi;

// Exported entry points implemented by native plugins:
// __declspec(dllexport) int overgrid_plugin_init(const OvergridHostApi* api);
// __declspec(dllexport) void overgrid_plugin_shutdown(void);
typedef int (*OvergridPluginInitFn)(const OvergridHostApi* api);
typedef void (*OvergridPluginShutdownFn)(void);

#ifdef __cplusplus
}
#endif
