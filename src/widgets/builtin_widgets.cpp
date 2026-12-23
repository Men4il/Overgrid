#include "widgets/builtin_widgets.hpp"
#include "render/ui_draw.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace overgrid {

BuiltinWidgets::BuiltinWidgets(CoreAudioController& audio, Callbacks cb)
    : audio_(audio), cb_(std::move(cb)) {}

TimerRuntime& BuiltinWidgets::get_timer(const TileItem& tile) {
    auto it = timers_.find(tile.id);
    if (it == timers_.end()) {
        TimerRuntime rt;
        rt.remaining_sec = std::max(10, tile.timer_preset_seconds);
        rt.last_tick_sec = now_seconds();
        it = timers_.emplace(tile.id, rt).first;
    }
    return it->second;
}

RectF BuiltinWidgets::media_slider_rect(RectF r) const {
    float cy = r.y + r.h * 0.68f;
    float pad = 16.0f;
    float left = r.x + pad + 38.0f;
    float right = r.right() - pad - 48.0f;
    return { left, cy - 12.0f, std::max(30.0f, right - left), 24.0f };
}

void BuiltinWidgets::render_media(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                                  const TileItem&, RectF r, PointF mouse, float alpha) {
    if (r.w < 80.0f || r.h < 60.0f) return;

    // Header label
    RectF hdr{ r.x + 14.0f, r.y + 10.0f, r.w - 80.0f, 22.0f };
    ui_draw::draw_text(dc, gpu, "Медиа-пульт", hdr, 12.5f, theme.text_secondary.with_alpha(alpha), FontStyleKey::SemiBold);

    // Transport buttons centered
    float btn_w = 40.0f, btn_h = 36.0f, gap = 10.0f;
    float total_w = btn_w * 3.0f + gap * 2.0f;
    float sx = r.x + (r.w - total_w) * 0.5f;
    float sy = r.y + r.h * 0.36f - btn_h * 0.5f;

    RectF b_prev{ sx, sy, btn_w, btn_h };
    RectF b_play{ sx + btn_w + gap, sy, btn_w, btn_h };
    RectF b_next{ sx + (btn_w + gap) * 2.0f, sy, btn_w, btn_h };

    ui_draw::IconId i_prev = ui_draw::IconId::Prev;
    ui_draw::IconId i_play = ui_draw::IconId::Play;
    ui_draw::IconId i_next = ui_draw::IconId::Next;

    ui_draw::draw_button(dc, gpu, theme, b_prev, "", &i_prev, b_prev.contains(mouse.x, mouse.y), false);
    ui_draw::draw_button(dc, gpu, theme, b_play, "", &i_play, b_play.contains(mouse.x, mouse.y), true);
    ui_draw::draw_button(dc, gpu, theme, b_next, "", &i_next, b_next.contains(mouse.x, mouse.y), false);

    // Volume row
    float vol = audio_.volume();
    bool muted = audio_.muted();
    int vol_pct = static_cast<int>(std::lround(vol * 100.0f));
    RectF slider_r = media_slider_rect(r);
    RectF mute_r{ r.x + 14.0f, slider_r.y - 4.0f, 32.0f, 32.0f };
    ui_draw::IconId i_vol = (muted || vol_pct == 0) ? ui_draw::IconId::VolumeMute
                          : (vol_pct < 50 ? ui_draw::IconId::VolumeLow : ui_draw::IconId::VolumeHigh);
    ui_draw::draw_button(dc, gpu, theme, mute_r, "", &i_vol, mute_r.contains(mouse.x, mouse.y), muted, false, 8.0f);
    ui_draw::draw_slider(dc, theme, slider_r, muted ? 0.0f : vol, slider_r.contains(mouse.x, mouse.y));

    RectF pct_r{ slider_r.right() + 6.0f, slider_r.y, 44.0f, slider_r.h };
    std::string vol_txt = muted ? "MUTE" : (std::to_string(vol_pct) + "%");
    ui_draw::draw_text(dc, gpu, vol_txt, pct_r, 11.5f, theme.text_secondary.with_alpha(alpha),
                       FontStyleKey::SemiBold, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void BuiltinWidgets::render_timer(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                                  const TileItem& tile, RectF r, PointF mouse, float alpha) {
    if (r.w < 90.0f || r.h < 70.0f) return;
    auto& rt = get_timer(tile);

    // Mode toggle pills at top
    float pill_w = std::min(92.0f, (r.w - 36.0f) * 0.5f);
    float pill_x = r.x + 14.0f;
    float pill_y = r.y + 12.0f;
    RectF b_sw{ pill_x, pill_y, pill_w, 26.0f };
    RectF b_cd{ pill_x + pill_w + 6.0f, pill_y, pill_w, 26.0f };

    ui_draw::draw_button(dc, gpu, theme, b_sw, "Секундомер", nullptr, b_sw.contains(mouse.x, mouse.y), !rt.is_countdown, false, 8.0f, 11.0f);
    ui_draw::draw_button(dc, gpu, theme, b_cd, "Таймер", nullptr, b_cd.contains(mouse.x, mouse.y), rt.is_countdown, false, 8.0f, 11.0f);

    // Time readout
    double secs = rt.is_countdown ? std::max(0.0, rt.remaining_sec) : rt.elapsed_sec;
    int total = static_cast<int>(std::floor(secs));
    int hrs = total / 3600;
    int mins = (total % 3600) / 60;
    int sec = total % 60;
    char buf[32];
    if (hrs > 0) snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hrs, mins, sec);
    else snprintf(buf, sizeof(buf), "%02d:%02d", mins, sec);

    ColorF time_col = rt.finished_flash ? theme.danger_hover
                    : (rt.is_running ? ColorF{ 0.22f, 0.74f, 0.97f, alpha } : theme.text_primary.with_alpha(alpha));

    float time_y = rt.is_countdown ? r.y + r.h * 0.36f : r.y + r.h * 0.44f;
    RectF time_r{ r.x + 10.0f, time_y - 22.0f, r.w - 20.0f, 44.0f };
    ui_draw::draw_text(dc, gpu, buf, time_r, std::min(34.0f, r.w * 0.14f), time_col,
                       FontStyleKey::MonoBold, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Countdown presets row
    if (rt.is_countdown && r.h >= 150.0f) {
        static constexpr int kPresets[] = { 60, 300, 600, 900, 1500, 2700 };
        static constexpr const char* kLabels[] = { "1м", "5м", "10м", "15м", "25м", "45м" };
        int count = r.w >= 260.0f ? 6 : 4;
        float gap = 5.0f;
        float pw = (r.w - 28.0f - gap * (count - 1)) / count;
        float py = r.y + r.h * 0.57f;
        for (int i = 0; i < count; ++i) {
            RectF pr{ r.x + 14.0f + i * (pw + gap), py, pw, 22.0f };
            bool sel = tile.timer_preset_seconds == kPresets[i];
            ui_draw::draw_button(dc, gpu, theme, pr, kLabels[i], nullptr, pr.contains(mouse.x, mouse.y), sel, false, 6.0f, 10.5f);
        }
    }

    // Start/Pause + Reset buttons at bottom
    float bw = 42.0f, bh = 32.0f;
    float by = r.bottom() - bh - 12.0f;
    float bx = r.x + (r.w - (bw * 2.0f + 10.0f)) * 0.5f;
    RectF b_start{ bx, by, bw, bh };
    RectF b_reset{ bx + bw + 10.0f, by, bw, bh };
    ui_draw::IconId i_sp = rt.is_running ? ui_draw::IconId::Pause : ui_draw::IconId::Play;
    ui_draw::IconId i_rst = ui_draw::IconId::Reset;
    ui_draw::draw_button(dc, gpu, theme, b_start, "", &i_sp, b_start.contains(mouse.x, mouse.y), rt.is_running);
    ui_draw::draw_button(dc, gpu, theme, b_reset, "", &i_rst, b_reset.contains(mouse.x, mouse.y), false);
}

void BuiltinWidgets::render_notes_chrome(ID2D1DeviceContext* dc, GpuContext& gpu, const ThemePalette& theme,
                                         const TileItem& tile, RectF r, bool has_native_edit, float alpha) {
    RectF hdr{ r.x + 14.0f, r.y + 10.0f, r.w - 86.0f, 20.0f };
    ui_draw::draw_text(dc, gpu, tile.title.empty() ? "Заметки" : tile.title, hdr, 12.0f,
                       theme.text_secondary.with_alpha(alpha), FontStyleKey::SemiBold);
    if (!has_native_edit) {
        // Hidden HUD mode or non-editing display: render notes directly via DirectWrite
        RectF body{ r.x + 14.0f, r.y + 34.0f, std::max(10.0f, r.w - 28.0f), std::max(10.0f, r.h - 46.0f) };
        std::string text = tile.notes_text.empty() ? "Кликните, чтобы добавить заметку..." : tile.notes_text;
        ColorF col = tile.notes_text.empty() ? theme.text_muted.with_alpha(alpha) : theme.text_primary.with_alpha(alpha);
        ui_draw::draw_text(dc, gpu, text, body, 12.5f, col, FontStyleKey::Regular,
                           DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    }
}

bool BuiltinWidgets::handle_mouse_down(TileItem& tile, RectF r, PointF mouse) {
    if (tile.kind == TileKind::MediaWidget) {
        float btn_w = 40.0f, btn_h = 36.0f, gap = 10.0f;
        float total_w = btn_w * 3.0f + gap * 2.0f;
        float sx = r.x + (r.w - total_w) * 0.5f;
        float sy = r.y + r.h * 0.36f - btn_h * 0.5f;

        if (RectF{ sx, sy, btn_w, btn_h }.contains(mouse.x, mouse.y)) {
            CoreAudioController::send_media_key(VK_MEDIA_PREV_TRACK);
            return true;
        }
        if (RectF{ sx + btn_w + gap, sy, btn_w, btn_h }.contains(mouse.x, mouse.y)) {
            CoreAudioController::send_media_key(VK_MEDIA_PLAY_PAUSE);
            return true;
        }
        if (RectF{ sx + (btn_w + gap) * 2.0f, sy, btn_w, btn_h }.contains(mouse.x, mouse.y)) {
            CoreAudioController::send_media_key(VK_MEDIA_NEXT_TRACK);
            return true;
        }

        RectF slider_r = media_slider_rect(r);
        RectF mute_r{ r.x + 14.0f, slider_r.y - 4.0f, 32.0f, 32.0f };
        if (mute_r.contains(mouse.x, mouse.y)) {
            audio_.toggle_mute();
            if (cb_.on_redraw) cb_.on_redraw();
            return true;
        }
        if (slider_r.contains(mouse.x, mouse.y)) {
            dragging_volume_tile_ = tile.id;
            float t = std::clamp((mouse.x - (slider_r.x + 8.0f)) / std::max(4.0f, slider_r.w - 16.0f), 0.0f, 1.0f);
            audio_.set_volume(t);
            if (cb_.on_redraw) cb_.on_redraw();
            return true;
        }
    } else if (tile.kind == TileKind::TimerWidget) {
        auto& rt = get_timer(tile);
        float pill_w = std::min(92.0f, (r.w - 36.0f) * 0.5f);
        float pill_x = r.x + 14.0f;
        float pill_y = r.y + 12.0f;

        if (RectF{ pill_x, pill_y, pill_w, 26.0f }.contains(mouse.x, mouse.y)) {
            rt.is_countdown = false;
            rt.is_running = false;
            rt.finished_flash = false;
            if (cb_.on_redraw) cb_.on_redraw();
            return true;
        }
        if (RectF{ pill_x + pill_w + 6.0f, pill_y, pill_w, 26.0f }.contains(mouse.x, mouse.y)) {
            rt.is_countdown = true;
            rt.is_running = false;
            rt.finished_flash = false;
            if (rt.remaining_sec <= 0.0) rt.remaining_sec = std::max(10, tile.timer_preset_seconds);
            if (cb_.on_redraw) cb_.on_redraw();
            return true;
        }

        if (rt.is_countdown && r.h >= 150.0f) {
            static constexpr int kPresets[] = { 60, 300, 600, 900, 1500, 2700 };
            int count = r.w >= 260.0f ? 6 : 4;
            float gap = 5.0f;
            float pw = (r.w - 28.0f - gap * (count - 1)) / count;
            float py = r.y + r.h * 0.57f;
            for (int i = 0; i < count; ++i) {
                RectF pr{ r.x + 14.0f + i * (pw + gap), py, pw, 22.0f };
                if (pr.contains(mouse.x, mouse.y)) {
                    rt.is_running = false;
                    rt.finished_flash = false;
                    tile.timer_preset_seconds = kPresets[i];
                    rt.remaining_sec = kPresets[i];
                    if (cb_.on_save_requested) cb_.on_save_requested();
                    if (cb_.on_redraw) cb_.on_redraw();
                    return true;
                }
            }
        }

        float bw = 42.0f, bh = 32.0f;
        float by = r.bottom() - bh - 12.0f;
        float bx = r.x + (r.w - (bw * 2.0f + 10.0f)) * 0.5f;
        if (RectF{ bx, by, bw, bh }.contains(mouse.x, mouse.y)) {
            if (rt.is_countdown && rt.remaining_sec <= 0.0) rt.remaining_sec = std::max(10, tile.timer_preset_seconds);
            rt.is_running = !rt.is_running;
            rt.finished_flash = false;
            rt.last_tick_sec = now_seconds();
            if (cb_.on_redraw) cb_.on_redraw();
            return true;
        }
        if (RectF{ bx + bw + 10.0f, by, bw, bh }.contains(mouse.x, mouse.y)) {
            rt.is_running = false;
            rt.finished_flash = false;
            rt.elapsed_sec = 0.0;
            rt.remaining_sec = std::max(10, tile.timer_preset_seconds);
            if (cb_.on_redraw) cb_.on_redraw();
            return true;
        }
    }
    return false;
}

bool BuiltinWidgets::handle_mouse_move(TileItem& tile, RectF r, PointF mouse) {
    if (!dragging_volume_tile_.empty() && dragging_volume_tile_ == tile.id && tile.kind == TileKind::MediaWidget) {
        RectF slider_r = media_slider_rect(r);
        float t = std::clamp((mouse.x - (slider_r.x + 8.0f)) / std::max(4.0f, slider_r.w - 16.0f), 0.0f, 1.0f);
        audio_.set_volume(t);
        if (cb_.on_redraw) cb_.on_redraw();
        return true;
    }
    return false;
}

void BuiltinWidgets::handle_mouse_up() {
    dragging_volume_tile_.clear();
}

int BuiltinWidgets::hit_test_hover_id(const TileItem& tile, RectF r, PointF mouse) const {
    if (mouse.x < -500.0f) return 0;
    if (tile.kind == TileKind::MediaWidget) {
        float btn_w = 40.0f, btn_h = 36.0f, gap = 10.0f;
        float total_w = btn_w * 3.0f + gap * 2.0f;
        float sx = r.x + (r.w - total_w) * 0.5f;
        float sy = r.y + r.h * 0.36f - btn_h * 0.5f;
        if (RectF{ sx, sy, btn_w, btn_h }.contains(mouse.x, mouse.y)) return 1;
        if (RectF{ sx + btn_w + gap, sy, btn_w, btn_h }.contains(mouse.x, mouse.y)) return 2;
        if (RectF{ sx + (btn_w + gap) * 2.0f, sy, btn_w, btn_h }.contains(mouse.x, mouse.y)) return 3;
        RectF slider_r = media_slider_rect(r);
        RectF mute_r{ r.x + 14.0f, slider_r.y - 4.0f, 32.0f, 32.0f };
        if (mute_r.contains(mouse.x, mouse.y)) return 4;
        if (slider_r.contains(mouse.x, mouse.y)) return 5;
        return 0;
    }
    if (tile.kind == TileKind::TimerWidget) {
        float pill_w = std::min(92.0f, (r.w - 36.0f) * 0.5f);
        float pill_x = r.x + 14.0f;
        float pill_y = r.y + 12.0f;
        if (RectF{ pill_x, pill_y, pill_w, 26.0f }.contains(mouse.x, mouse.y)) return 10;
        if (RectF{ pill_x + pill_w + 6.0f, pill_y, pill_w, 26.0f }.contains(mouse.x, mouse.y)) return 11;

        auto it = timers_.find(tile.id);
        bool is_cd = (it != timers_.end() && it->second.is_countdown);
        if (is_cd && r.h >= 150.0f) {
            int count = r.w >= 260.0f ? 6 : 4;
            float gap = 5.0f;
            float pw = (r.w - 28.0f - gap * (count - 1)) / count;
            float py = r.y + r.h * 0.57f;
            for (int i = 0; i < count; ++i) {
                RectF pr{ r.x + 14.0f + i * (pw + gap), py, pw, 22.0f };
                if (pr.contains(mouse.x, mouse.y)) return 20 + i;
            }
        }
        float bw = 42.0f, bh = 32.0f;
        float by = r.bottom() - bh - 12.0f;
        float bx = r.x + (r.w - (bw * 2.0f + 10.0f)) * 0.5f;
        if (RectF{ bx, by, bw, bh }.contains(mouse.x, mouse.y)) return 30;
        if (RectF{ bx + bw + 10.0f, by, bw, bh }.contains(mouse.x, mouse.y)) return 31;
    }
    return 0;
}

bool BuiltinWidgets::tick_timers(BoardConfig& board) {
    bool any_running = false;
    double now = now_seconds();
    for (auto& tile : board.tiles) {
        if (tile.kind != TileKind::TimerWidget) continue;
        auto it = timers_.find(tile.id);
        if (it == timers_.end() || !it->second.is_running) continue;
        auto& rt = it->second;
        double dt = std::max(0.0, now - rt.last_tick_sec);
        rt.last_tick_sec = now;
        if (rt.is_countdown) {
            rt.remaining_sec -= dt;
            if (rt.remaining_sec <= 0.0) {
                rt.remaining_sec = 0.0;
                rt.is_running = false;
                rt.finished_flash = true;
                MessageBeep(MB_ICONEXCLAMATION);
                if (cb_.on_notify) {
                    cb_.on_notify("Таймер завершён", "Отсчёт (" + tile.title + ") достиг 00:00");
                }
            } else {
                any_running = true;
            }
        } else {
            rt.elapsed_sec += dt;
            any_running = true;
        }
    }
    return any_running;
}

bool BuiltinWidgets::has_running_timers() const {
    for (const auto& [_, rt] : timers_) {
        if (rt.is_running) return true;
    }
    return false;
}

} // namespace overgrid
