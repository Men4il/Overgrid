#pragma once

#include <windows.h>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace overgrid {

struct WindowInfo {
    HWND handle = nullptr;
    std::string title;
    std::string process_name;
    DWORD process_id = 0;

    std::string display_label() const {
        return process_name.empty() ? title : (title + "  [" + process_name + "]");
    }
};

namespace window_enumerator {

std::optional<WindowInfo> try_get_window_info(HWND hwnd, const std::unordered_set<HWND>* exclude = nullptr);
std::vector<WindowInfo> get_open_windows(const std::unordered_set<HWND>* exclude = nullptr);

} // namespace window_enumerator

} // namespace overgrid
