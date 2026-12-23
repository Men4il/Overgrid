#pragma once

#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "render/dcomp_window.hpp"
#include <string>
#include <vector>

namespace overgrid {

/// Click-through GPU DirectComposition notification overlay (Caelestia Shell style).
class ToastWindow final : public DCompWindow {
public:
    ToastWindow(GpuContext& gpu, const ThemePalette& theme);

    bool create(HINSTANCE hinst);
    void position_on_monitor(const MonitorInfo& mon);
    void show_toast(const std::string& title, const std::string& message,
                    const std::string& icon = "ℹ", double duration_sec = 3.6);

    // Advances animations; returns true while enter/exit animations are actively running
    bool tick(double now_sec);
    bool is_animating() const { return animating_; }
    bool has_active_toasts() const { return !toasts_.empty(); }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    struct ToastEntry {
        std::string title;
        std::string message;
        std::string icon;
        double start_sec = 0.0;
        double duration_sec = 3.6;
    };

    static constexpr int kMaxToasts = 4;
    static constexpr float kWidthDip = 356.0f;
    static constexpr float kHeightDip = 380.0f;
    static constexpr UINT_PTR kWakeTimerId = 5101;

    const ThemePalette& theme_;
    std::vector<ToastEntry> toasts_;
    bool animating_ = false;
};

} // namespace overgrid
