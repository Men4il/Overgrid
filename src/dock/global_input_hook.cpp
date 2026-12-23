#include "dock/global_input_hook.hpp"

namespace overgrid {

GlobalInputHook* GlobalInputHook::s_instance_ = nullptr;

GlobalInputHook::GlobalInputHook(Callbacks cb) : cb_(std::move(cb)) {
    s_instance_ = this;
}

GlobalInputHook::~GlobalInputHook() {
    uninstall();
    if (s_instance_ == this) s_instance_ = nullptr;
}

void GlobalInputHook::set_active(bool active) {
    if (active) install();
    else uninstall();
}

void GlobalInputHook::install() {
    HMODULE mod = GetModuleHandleW(nullptr);
    if (!mouse_hook_) mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, &GlobalInputHook::mouse_proc, mod, 0);
    if (!keyboard_hook_) keyboard_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &GlobalInputHook::keyboard_proc, mod, 0);

    left_alt_held_ = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
    right_alt_held_ = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
    if (cb_.on_alt_changed) {
        cb_.on_alt_changed(left_alt_held_ || right_alt_held_);
    }
}

void GlobalInputHook::uninstall() {
    if (is_dragging_) {
        is_dragging_ = false;
        if (cb_.on_drag_end) cb_.on_drag_end();
    }
    space_held_ = false;
    space_down_time_ = 0;
    space_used_for_drag_ = false;
    space_replayed_ = false;

    bool had_alt = left_alt_held_ || right_alt_held_;
    left_alt_held_ = false;
    right_alt_held_ = false;
    if (had_alt && cb_.on_alt_changed) {
        cb_.on_alt_changed(false);
    }

    if (mouse_hook_) {
        UnhookWindowsHookEx(mouse_hook_);
        mouse_hook_ = nullptr;
    }
    if (keyboard_hook_) {
        UnhookWindowsHookEx(keyboard_hook_);
        keyboard_hook_ = nullptr;
    }
}

bool GlobalInputHook::is_space_drag_modifier_down() const {
    bool space_down = (space_held_ && !space_replayed_) || ((GetAsyncKeyState(VK_SPACE) & 0x8000) != 0);
    if (!space_down) return false;
    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt = left_alt_held_ || right_alt_held_ || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    return !ctrl && !alt;
}

bool GlobalInputHook::is_modifier_or_control_vk(DWORD vk) {
    switch (vk) {
        case VK_SHIFT:
        case VK_LSHIFT:
        case VK_RSHIFT:
        case VK_CONTROL:
        case VK_LCONTROL:
        case VK_RCONTROL:
        case VK_MENU:
        case VK_LMENU:
        case VK_RMENU:
        case VK_LWIN:
        case VK_RWIN:
        case VK_CAPITAL:
        case VK_NUMLOCK:
        case VK_SCROLL:
        case VK_ESCAPE:
            return true;
        default:
            return false;
    }
}

void GlobalInputHook::replay_space_tap() {
    WORD sc = static_cast<WORD>(MapVirtualKeyW(VK_SPACE, MAPVK_VK_TO_VSC));
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_SPACE;
    inputs[0].ki.wScan = sc;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_SPACE;
    inputs[1].ki.wScan = sc;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void GlobalInputHook::replay_space_and_key(const KBDLLHOOKSTRUCT& kb) {
    WORD space_sc = static_cast<WORD>(MapVirtualKeyW(VK_SPACE, MAPVK_VK_TO_VSC));
    INPUT inputs[3]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_SPACE;
    inputs[0].ki.wScan = space_sc;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_SPACE;
    inputs[1].ki.wScan = space_sc;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = static_cast<WORD>(kb.vkCode);
    inputs[2].ki.wScan = static_cast<WORD>(kb.scanCode);
    if (kb.flags & LLKHF_EXTENDED) {
        inputs[2].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    SendInput(3, inputs, sizeof(INPUT));
}

LRESULT CALLBACK GlobalInputHook::mouse_proc(int code, WPARAM wparam, LPARAM lparam) {
    auto* self = s_instance_;
    if (code >= 0 && self) {
        auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
        if ((wparam == WM_LBUTTONDOWN || wparam == WM_RBUTTONDOWN) && !self->is_dragging_) {
            if ((info->flags & LLMHF_INJECTED) == 0) {
                if (self->cb_.on_mouse_down && self->cb_.on_mouse_down(info->pt.x, info->pt.y)) {
                    return 1;
                }
                if (wparam == WM_LBUTTONDOWN && self->is_space_drag_modifier_down()) {
                    self->space_used_for_drag_ = true;
                    if (self->cb_.try_start_drag && self->cb_.try_start_drag(info->pt.x, info->pt.y)) {
                        self->is_dragging_ = true;
                        return 1;
                    }
                }
            }
        } else if (wparam == WM_MOUSEMOVE) {
            if (self->is_dragging_) {
                if (self->cb_.on_drag_move) self->cb_.on_drag_move(info->pt.x, info->pt.y);
            } else if (self->cb_.on_mouse_move) {
                self->cb_.on_mouse_move(info->pt.x, info->pt.y);
            }
        } else if (wparam == WM_LBUTTONUP && self->is_dragging_) {
            self->is_dragging_ = false;
            if (self->cb_.on_drag_end) self->cb_.on_drag_end();
            return 1;
        }
    }
    return CallNextHookEx(self ? self->mouse_hook_ : nullptr, code, wparam, lparam);
}

LRESULT CALLBACK GlobalInputHook::keyboard_proc(int code, WPARAM wparam, LPARAM lparam) {
    auto* self = s_instance_;
    if (code >= 0 && self) {
        auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam);
        bool is_down = (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN);
        bool is_up = (wparam == WM_KEYUP || wparam == WM_SYSKEYUP);

        // Passively observe Alt state for Alt-only cell chrome controls (never swallow Alt)
        if ((is_down || is_up) && (kb->vkCode == VK_LMENU || kb->vkCode == VK_RMENU || kb->vkCode == VK_MENU)) {
            bool prev_alt = self->left_alt_held_ || self->right_alt_held_;
            if (kb->vkCode == VK_LMENU) self->left_alt_held_ = is_down;
            else if (kb->vkCode == VK_RMENU) self->right_alt_held_ = is_down;
            else {
                self->left_alt_held_ = is_down;
                self->right_alt_held_ = is_down;
            }
            bool cur_alt = self->left_alt_held_ || self->right_alt_held_;
            if (cur_alt != prev_alt && self->cb_.on_alt_changed) {
                self->cb_.on_alt_changed(cur_alt);
            }
        }

        // Always pass through injected keys (including our own single-tap Space replay)
        if ((kb->flags & LLKHF_INJECTED) != 0) {
            return CallNextHookEx(self->keyboard_hook_, code, wparam, lparam);
        }

        if (self->is_dragging_ && kb->vkCode == VK_ESCAPE && is_down) {
            self->is_dragging_ = false;
            if (self->cb_.on_drag_end) self->cb_.on_drag_end();
            return 1;
        }

        if (kb->vkCode == VK_SPACE) {
            if (is_down) {
                if (!self->space_held_) {
                    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                    bool alt = self->left_alt_held_ || self->right_alt_held_ || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
                    bool can_intercept = !self->cb_.can_intercept_space || self->cb_.can_intercept_space();
                    if (!ctrl && !alt && can_intercept) {
                        self->space_held_ = true;
                        self->space_down_time_ = kb->time;
                        self->space_used_for_drag_ = false;
                        self->space_replayed_ = false;
                        return 1;
                    }
                } else {
                    // Key auto-repeat while holding Space -> definitely a hold, not a single tap
                    self->space_used_for_drag_ = true;
                    return 1;
                }
            } else if (is_up && self->space_held_) {
                DWORD elapsed = kb->time - self->space_down_time_;
                bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                bool alt = self->left_alt_held_ || self->right_alt_held_ || ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
                bool should_tap = !ctrl && !alt && !self->space_used_for_drag_ && !self->space_replayed_ &&
                                  !self->is_dragging_ && elapsed < kSpaceTapMaxMs;
                self->space_held_ = false;
                self->space_used_for_drag_ = false;
                self->space_replayed_ = false;
                if (should_tap) {
                    replay_space_tap();
                }
                return 1;
            }
        } else if (is_down && self->space_held_ && !self->is_dragging_ &&
                   !self->space_used_for_drag_ && !self->space_replayed_ &&
                   !is_modifier_or_control_vk(kb->vkCode)) {
            // Fast typing rollover (e.g. pressing next letter before Space is released):
            // replay Space strictly before this key so fast typing never drops or swaps spaces.
            DWORD elapsed = kb->time - self->space_down_time_;
            if (elapsed < kSpaceTapMaxMs) {
                self->space_replayed_ = true;
                self->space_used_for_drag_ = true;
                replay_space_and_key(*kb);
                return 1;
            }
        }
    }
    return CallNextHookEx(self ? self->keyboard_hook_ : nullptr, code, wparam, lparam);
}

} // namespace overgrid
