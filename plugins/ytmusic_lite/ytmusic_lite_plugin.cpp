#include "overgrid_plugin_sdk.h"
#include <windows.h>
#include <shellapi.h>

namespace {

const OvergridHostApi* g_api = nullptr;

void send_vk(WORD vk) {
    INPUT in[2]{};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = vk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

void open_ytmusic(void*) {
    ShellExecuteW(nullptr, L"open", L"https://music.youtube.com/", nullptr, nullptr, SW_SHOWNORMAL);
}

void on_render_ytmusic(const char*, float w, float h, const OvergridDrawApi* draw, void*) {
    if (!draw) return;
    uint32_t text_p = draw->get_theme_color(draw->internal_ctx, "Overlay.Text.Primary");
    uint32_t text_s = draw->get_theme_color(draw->internal_ctx, "Overlay.Text.Secondary");
    uint32_t ctrl   = draw->get_theme_color(draw->internal_ctx, "Overlay.Control.Idle");
    uint32_t accent = 0xFFE11D48u; // YouTube Music crimson accent

    draw->draw_text(draw->internal_ctx, "YouTube Music Lite", 14.0f, 12.0f, w - 80.0f, 22.0f,
                    13.0f, 1, 0, 0, 1, text_p);
    draw->draw_text(draw->internal_ctx, "Нативный контроллер (< 2 МБ RAM, без WebView2)", 14.0f, 34.0f, w - 28.0f, 18.0f,
                    11.0f, 0, 0, 0, 1, text_s);

    float bw = 46.0f, bh = 36.0f, gap = 10.0f;
    float total = bw * 3.0f + gap * 2.0f;
    float sx = (w - total) * 0.5f;
    float sy = h * 0.44f - bh * 0.5f;

    draw->fill_rounded_rect(draw->internal_ctx, sx, sy, bw, bh, 10.0f, ctrl);
    draw->draw_text(draw->internal_ctx, "⏮", sx, sy, bw, bh, 15.0f, 0, 0, 1, 1, text_p);

    draw->fill_rounded_rect(draw->internal_ctx, sx + bw + gap, sy, bw, bh, 10.0f, accent);
    draw->draw_text(draw->internal_ctx, "⏯", sx + bw + gap, sy, bw, bh, 15.0f, 0, 0, 1, 1, text_p);

    draw->fill_rounded_rect(draw->internal_ctx, sx + (bw + gap) * 2.0f, sy, bw, bh, 10.0f, ctrl);
    draw->draw_text(draw->internal_ctx, "⏭", sx + (bw + gap) * 2.0f, sy, bw, bh, 15.0f, 0, 0, 1, 1, text_p);

    float obw = w - 28.0f;
    float oby = h - 42.0f;
    draw->fill_rounded_rect(draw->internal_ctx, 14.0f, oby, obw, 30.0f, 9.0f, ctrl);
    draw->draw_text(draw->internal_ctx, "Открыть music.youtube.com", 14.0f, oby, obw, 30.0f, 11.5f, 1, 0, 1, 1, text_p);
}

int on_click_ytmusic(const char*, float lx, float ly, float w, float h, void*) {
    float bw = 46.0f, bh = 36.0f, gap = 10.0f;
    float total = bw * 3.0f + gap * 2.0f;
    float sx = (w - total) * 0.5f;
    float sy = h * 0.44f - bh * 0.5f;

    if (ly >= sy && ly <= sy + bh) {
        if (lx >= sx && lx <= sx + bw) { send_vk(VK_MEDIA_PREV_TRACK); return 1; }
        if (lx >= sx + bw + gap && lx <= sx + bw * 2.0f + gap) { send_vk(VK_MEDIA_PLAY_PAUSE); return 1; }
        if (lx >= sx + (bw + gap) * 2.0f && lx <= sx + total) { send_vk(VK_MEDIA_NEXT_TRACK); return 1; }
    }
    if (ly >= h - 42.0f && ly <= h - 12.0f && lx >= 14.0f && lx <= w - 14.0f) {
        open_ytmusic(nullptr);
        return 1;
    }
    return 0;
}

} // namespace

extern "C" __declspec(dllexport) int overgrid_plugin_init(const OvergridHostApi* api) {
    if (!api || api->abi_version != OVERGRID_PLUGIN_ABI_VERSION) return -1;
    g_api = api;

    OvergridWidgetDesc desc{};
    desc.type_id = "ytmusic-lite";
    desc.display_name = "YT Music";
    desc.icon_utf8 = "♫";
    desc.default_width = 320.0;
    desc.default_height = 170.0;
    desc.refresh_interval_ms = 0; // Zero polling!
    desc.on_render = &on_render_ytmusic;
    desc.on_click = &on_click_ytmusic;
    api->register_widget(api->host_handle, api->plugin_id, &desc);

    api->register_dock_badge(api->host_handle, api->plugin_id, "♫ YT",
                             "Открыть YouTube Music", &open_ytmusic, nullptr);
    api->register_tray_item(api->host_handle, api->plugin_id, "Открыть YouTube Music", &open_ytmusic, nullptr);
    return 0;
}

extern "C" __declspec(dllexport) void overgrid_plugin_shutdown(void) {
    g_api = nullptr;
}
