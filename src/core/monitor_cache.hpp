#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace overgrid {

struct MonitorInfo {
    HMONITOR handle = nullptr;
    RECT bounds{};
    RECT work_area{};
    bool is_primary = false;
    float dpi_scale = 1.0f;
    std::string label;
};

/// Zero-polling monitor cache updated exclusively on startup and WM_DISPLAYCHANGE.
class MonitorCache {
public:
    MonitorCache();

    void refresh();
    const std::vector<MonitorInfo>& monitors() const { return monitors_; }
    MonitorInfo get(int index) const;
    MonitorInfo from_point(POINT pt) const;
    MonitorInfo from_rect(const RECT& rc) const;
    RECT virtual_rightmost_bounds() const;

private:
    std::vector<MonitorInfo> monitors_;
};

} // namespace overgrid
