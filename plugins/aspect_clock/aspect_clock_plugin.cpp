#include "overgrid_plugin_sdk.h"
#include <windows.h>
#include <cmath>
#include <cstdio>

namespace {

const OvergridHostApi* g_api = nullptr;

void on_tile_resizing(void* ctx_ptr, void*) {
    auto* ctx = static_cast<OvergridTileResizeCtx*>(ctx_ptr);
    if (ctx && ctx->is_shift_pressed) {
        ctx->proposed_height = std::round(ctx->proposed_width * 9.0 / 16.0);
    }
}

void on_render_clock(const char*, float w, float h, const OvergridDrawApi* draw, void*) {
    if (!draw) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);

    char time_buf[16];
    snprintf(time_buf, sizeof(time_buf), "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);

    char date_buf[64];
    snprintf(date_buf, sizeof(date_buf), "%02u.%02u.%04u", st.wDay, st.wMonth, st.wYear);

    uint32_t primary = draw->get_theme_color(draw->internal_ctx, "Overlay.Text.Primary");
    uint32_t secondary = draw->get_theme_color(draw->internal_ctx, "Overlay.Text.Secondary");

    float font_sz = w < 180.0f ? 22.0f : 34.0f;
    draw->draw_text(draw->internal_ctx, time_buf, 8.0f, h * 0.22f, w - 16.0f, h * 0.42f,
                    font_sz, 1, 1, 1, 1, primary);
    draw->draw_text(draw->internal_ctx, date_buf, 8.0f, h * 0.62f, w - 16.0f, h * 0.24f,
                    12.5f, 0, 0, 1, 1, secondary);
}

void on_badge_click(void*) {
    if (g_api && g_api->show_notification) {
        g_api->show_notification(g_api->host_handle, "Aspect Lock 16:9",
                                 "Удерживайте Shift при изменении размера ячейки для фиксации 16:9", "✦");
    }
}

} // namespace

extern "C" __declspec(dllexport) int overgrid_plugin_init(const OvergridHostApi* api) {
    if (!api || api->abi_version != OVERGRID_PLUGIN_ABI_VERSION) return -1;
    g_api = api;

    api->register_hook(api->host_handle, api->plugin_id, OVERGRID_HOOK_TILE_RESIZING, 100, &on_tile_resizing, nullptr);

    OvergridWidgetDesc clock_desc{};
    clock_desc.type_id = "digital-clock";
    clock_desc.display_name = "Часы";
    clock_desc.icon_utf8 = "🕒";
    clock_desc.default_width = 260.0;
    clock_desc.default_height = 140.0;
    clock_desc.refresh_interval_ms = 1000;
    clock_desc.on_render = &on_render_clock;
    api->register_widget(api->host_handle, api->plugin_id, &clock_desc);

    api->register_dock_badge(api->host_handle, api->plugin_id, "16:9",
                             "Aspect Lock 16:9 (Shift + ресайз)", &on_badge_click, nullptr);
    return 0;
}

extern "C" __declspec(dllexport) void overgrid_plugin_shutdown(void) {
    g_api = nullptr;
}
