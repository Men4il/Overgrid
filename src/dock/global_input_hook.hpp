#pragma once

#include <windows.h>
#include <functional>

namespace overgrid {

/// Active-overlay-only low-level mouse & keyboard hook for Space + Left-Click-Drag anywhere on a cell.
/// Automatically unhooks when overlay is hidden (zero overhead in HUD mode).
class GlobalInputHook {
public:
    struct Callbacks {
        std::function<bool()> can_intercept_space;
        std::function<bool(int screen_x, int screen_y)> try_start_drag;
        std::function<void(int screen_x, int screen_y)> on_drag_move;
        std::function<void()> on_drag_end;
        std::function<void(int screen_x, int screen_y)> on_mouse_move;
        std::function<bool(int screen_x, int screen_y)> on_mouse_down;
        std::function<void(bool alt_down)> on_alt_changed;
    };

    explicit GlobalInputHook(Callbacks cb);
    ~GlobalInputHook();

    void set_active(bool active);
    bool is_dragging() const { return is_dragging_; }

private:
    static constexpr DWORD kSpaceTapMaxMs = 280;

    static LRESULT CALLBACK mouse_proc(int code, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK keyboard_proc(int code, WPARAM wparam, LPARAM lparam);
    static void replay_space_tap();
    static void replay_space_and_key(const KBDLLHOOKSTRUCT& kb);
    static bool is_modifier_or_control_vk(DWORD vk);
    bool is_space_drag_modifier_down() const;

    void install();
    void uninstall();

    Callbacks cb_;
    HHOOK mouse_hook_ = nullptr;
    HHOOK keyboard_hook_ = nullptr;
    bool is_dragging_ = false;

    // Space hold-vs-tap suppression state
    bool space_held_ = false;
    DWORD space_down_time_ = 0;
    bool space_used_for_drag_ = false;
    bool space_replayed_ = false;

    // Passive Alt modifier tracking for TileChrome buttons
    bool left_alt_held_ = false;
    bool right_alt_held_ = false;

    static GlobalInputHook* s_instance_;
};

} // namespace overgrid
