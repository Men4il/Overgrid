#pragma once

#include <windows.h>
#include <functional>

namespace overgrid {

/// Active-overlay-only low-level mouse & keyboard hook for Space + Left-Click-Drag anywhere on a cell.
/// Automatically unhooks when overlay is hidden (zero overhead in HUD mode).
class GlobalInputHook {
public:
    struct Callbacks {
        std::function<bool(int screen_x, int screen_y)> try_start_drag;
        std::function<void(int screen_x, int screen_y)> on_drag_move;
        std::function<void()> on_drag_end;
        std::function<void(int screen_x, int screen_y)> on_mouse_move;
    };

    explicit GlobalInputHook(Callbacks cb);
    ~GlobalInputHook();

    void set_active(bool active);
    bool is_dragging() const { return is_dragging_; }

private:
    static LRESULT CALLBACK mouse_proc(int code, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK keyboard_proc(int code, WPARAM wparam, LPARAM lparam);
    static bool is_space_drag_modifier_down();

    void install();
    void uninstall();

    Callbacks cb_;
    HHOOK mouse_hook_ = nullptr;
    HHOOK keyboard_hook_ = nullptr;
    bool is_dragging_ = false;

    static GlobalInputHook* s_instance_;
};

} // namespace overgrid
