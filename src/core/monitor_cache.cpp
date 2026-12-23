#include "core/monitor_cache.hpp"
#include <shellscalingapi.h>
#include <algorithm>

#pragma comment(lib, "Shcore.lib")

namespace overgrid {

MonitorCache::MonitorCache() {
    refresh();
}

void MonitorCache::refresh() {
    monitors_.clear();

    struct Ctx {
        std::vector<MonitorInfo>* out;
    } ctx{ &monitors_ };

    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hmon, HDC, LPRECT, LPARAM lparam) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lparam);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hmon, &mi)) {
            MonitorInfo info;
            info.handle = hmon;
            info.bounds = mi.rcMonitor;
            info.work_area = mi.rcWork;
            info.is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            UINT dpi_x = 96, dpi_y = 96;
            if (SUCCEEDED(GetDpiForMonitor(hmon, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) && dpi_x > 0) {
                info.dpi_scale = static_cast<float>(dpi_x) / 96.0f;
            }
            c->out->push_back(std::move(info));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (monitors_.empty()) {
        MonitorInfo fallback;
        fallback.bounds = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        fallback.work_area = fallback.bounds;
        fallback.is_primary = true;
        fallback.dpi_scale = 1.0f;
        monitors_.push_back(fallback);
    }

    // Sort primary first or left-to-right deterministically, then assign readable labels
    for (size_t i = 0; i < monitors_.size(); ++i) {
        monitors_[i].label = "Монитор " + std::to_string(i + 1) + (monitors_[i].is_primary ? " (Осн.)" : "");
    }
}

MonitorInfo MonitorCache::get(int index) const {
    if (monitors_.empty()) {
        MonitorInfo fallback;
        fallback.bounds = { 0, 0, 1920, 1080 };
        fallback.work_area = fallback.bounds;
        fallback.is_primary = true;
        return fallback;
    }
    int idx = std::clamp(index, 0, static_cast<int>(monitors_.size()) - 1);
    return monitors_[idx];
}

MonitorInfo MonitorCache::from_point(POINT pt) const {
    for (const auto& m : monitors_) {
        if (PtInRect(&m.bounds, pt)) return m;
    }
    return get(0);
}

MonitorInfo MonitorCache::from_rect(const RECT& rc) const {
    POINT center{ (rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2 };
    return from_point(center);
}

RECT MonitorCache::virtual_rightmost_bounds() const {
    RECT best = get(0).bounds;
    for (const auto& m : monitors_) {
        if (m.bounds.right > best.right) best = m.bounds;
    }
    return best;
}

} // namespace overgrid
