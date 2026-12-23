#include "ui/toast_window.hpp"
#include "render/ui_draw.hpp"
#include <algorithm>
#include <cmath>

namespace overgrid {

ToastWindow::ToastWindow(GpuContext& gpu, const ThemePalette& theme)
    : DCompWindow(gpu), theme_(theme) {}

bool ToastWindow::create(HINSTANCE hinst) {
    return create_window(
        hinst,
        L"OvergridNativeToast",
        L"Overgrid Toasts",
        WS_POPUP,
        WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        0, 0, 356, 380);
}

void ToastWindow::position_on_monitor(const MonitorInfo& mon) {
    int pw = static_cast<int>(std::lround(kWidthDip * mon.dpi_scale));
    int ph = static_cast<int>(std::lround(kHeightDip * mon.dpi_scale));
    int px = mon.bounds.right - pw - static_cast<int>(std::lround(12.0f * mon.dpi_scale));
    int py = mon.bounds.top + static_cast<int>(std::lround(12.0f * mon.dpi_scale));
    set_bounds(px, py, pw, ph, mon.dpi_scale, HWND_TOPMOST);
}

void ToastWindow::show_toast(const std::string& title, const std::string& message,
                             const std::string& icon, double duration_sec) {
    while (static_cast<int>(toasts_.size()) >= kMaxToasts) {
        toasts_.erase(toasts_.begin());
    }
    toasts_.push_back({ title, message, icon.empty() ? "ℹ" : icon, now_seconds(), duration_sec });
    show(false);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    invalidate();
}

bool ToastWindow::tick(double now_sec) {
    if (toasts_.empty()) return false;

    constexpr double kExitDur = 0.25;
    size_t before = toasts_.size();
    std::erase_if(toasts_, [&](const ToastEntry& t) {
        return (now_sec - t.start_sec) > (t.duration_sec + kExitDur);
    });

    if (toasts_.empty()) {
        hide();
        return false;
    }

    // Only need continuous frames during enter/exit animations or right before exit
    bool animating = (toasts_.size() != before);
    for (const auto& t : toasts_) {
        double age = now_sec - t.start_sec;
        if (age < 0.35 || age >= t.duration_sec - 0.05) {
            animating = true;
            break;
        }
    }
    if (animating) invalidate();
    return true;
}

void ToastWindow::on_render(ID2D1DeviceContext* dc, float width_dip, float) {
    double now = now_seconds();
    float y = 6.0f;

    for (const auto& t : toasts_) {
        double age = now - t.start_sec;
        float enter_t = ease_out_quint(static_cast<float>(age / 0.31));
        float exit_t = 0.0f;
        if (age > t.duration_sec) {
            exit_t = ease_in_out_cubic(static_cast<float>((age - t.duration_sec) / 0.25));
        }

        float opacity = std::clamp(enter_t * (1.0f - exit_t), 0.0f, 1.0f);
        float slide_x = lerp(36.0f, 0.0f, enter_t) + lerp(0.0f, 34.0f, exit_t);
        float card_h = t.message.empty() ? 54.0f : 72.0f;
        float eff_h = card_h * (1.0f - exit_t);

        if (opacity > 0.01f && eff_h > 4.0f) {
            RectF card{ 8.0f + slide_x, y, width_dip - 16.0f, card_h };
            ui_draw::fill_rounded_rect(dc, card, 16.0f, theme_.surface_base.with_alpha(theme_.surface_base.a * opacity));
            ui_draw::stroke_rounded_rect(dc, card, 16.0f, 1.0f, theme_.border_accent.with_alpha(theme_.border_accent.a * opacity));

            // Left circular icon badge
            PointF ic_center{ card.x + 26.0f, card.y + card.h * 0.5f };
            ui_draw::fill_circle(dc, ic_center, 15.0f, theme_.control_hover.with_alpha(opacity));
            ui_draw::draw_text(dc, gpu_, t.icon,
                               { ic_center.x - 14.0f, ic_center.y - 14.0f, 28.0f, 28.0f },
                               13.5f, theme_.text_primary.with_alpha(opacity),
                               FontStyleKey::Regular, DWRITE_TEXT_ALIGNMENT_CENTER);

            // Title + "• сейчас"
            RectF title_r{ card.x + 50.0f, card.y + 10.0f, card.w - 62.0f, 20.0f };
            ui_draw::draw_text(dc, gpu_, t.title + "  • сейчас", title_r, 12.5f,
                               theme_.text_primary.with_alpha(opacity), FontStyleKey::SemiBold);

            if (!t.message.empty()) {
                RectF body_r{ card.x + 50.0f, card.y + 31.0f, card.w - 62.0f, 34.0f };
                ui_draw::draw_text(dc, gpu_, t.message, body_r, 11.5f,
                                   theme_.text_secondary.with_alpha(opacity), FontStyleKey::Regular,
                                   DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
            }
        }

        y += eff_h + 9.0f * (1.0f - exit_t);
    }
}

} // namespace overgrid
