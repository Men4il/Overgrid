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
    void set_hotkeys(uint32_t drag_vk, uint32_t controls_vk);
    bool is_dragging() const { return is_dragging_; }

private:
    static constexpr DWORD kSpaceTapMaxMs = 280;

    static LRESULT CALLBACK mouse_proc(int code, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK keyboard_proc(int code, WPARAM wparam, LPARAM lparam);
    static void replay_key_tap(uint32_t vk);
    static void replay_key_and_next(uint32_t vk, const KBDLLHOOKSTRUCT& kb);
    static bool is_modifier_or_control_vk(DWORD vk);
    static bool is_pure_modifier_vk(uint32_t vk);
    static bool matches_vk(DWORD hook_vk, uint32_t target_vk);
    static bool is_vk_physically_down(uint32_t target_vk);
    bool is_space_drag_modifier_down() const;

    void install();
    void uninstall();

    Callbacks cb_;
    HHOOK mouse_hook_ = nullptr;
    HHOOK keyboard_hook_ = nullptr;
    bool is_dragging_ = false;

    uint32_t drag_vk_ = VK_SPACE;
    uint32_t controls_vk_ = VK_MENU;

    // Hold-vs-tap suppression state for drag key
    bool space_held_ = false;
    DWORD space_down_time_ = 0;
    bool space_used_for_drag_ = false;
    bool space_replayed_ = false;

    // Passive controls-key tracking for TileChrome buttons
    bool controls_left_held_ = false;
    bool controls_right_held_ = false;

    static GlobalInputHook* s_instance_;
};

} // namespace overgrid
