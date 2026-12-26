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

void GlobalInputHook::set_hotkeys(uint32_t drag_vk, uint32_t controls_vk) {
    bool controls_changed = (controls_vk_ != controls_vk);
    bool drag_changed = (drag_vk_ != drag_vk);
    drag_vk_ = drag_vk;
    controls_vk_ = controls_vk;

    if (drag_changed) {
        if (is_dragging_) {
            is_dragging_ = false;
            if (cb_.on_drag_end) cb_.on_drag_end();
        }
        space_held_ = false;
        space_down_time_ = 0;
        space_used_for_drag_ = false;
        space_replayed_ = false;
    }

    if (controls_changed) {
        bool had_ctrl = controls_left_held_ || controls_right_held_;
        controls_left_held_ = false;
        controls_right_held_ = false;
        if (controls_vk_ != 0 && keyboard_hook_) {
            if (controls_vk_ == VK_MENU) {
                controls_left_held_ = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
                controls_right_held_ = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
            } else if (controls_vk_ == VK_CONTROL) {
                controls_left_held_ = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
                controls_right_held_ = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
            } else if (controls_vk_ == VK_SHIFT) {
                controls_left_held_ = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0;
                controls_right_held_ = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
            } else {
                controls_left_held_ = is_vk_physically_down(controls_vk_);
            }
        }
        bool cur_ctrl = controls_left_held_ || controls_right_held_;
        if (cur_ctrl != had_ctrl && cb_.on_alt_changed) {
            cb_.on_alt_changed(cur_ctrl);
        }
    }
}

void GlobalInputHook::install() {
    HMODULE mod = GetModuleHandleW(nullptr);
    if (!mouse_hook_) mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, &GlobalInputHook::mouse_proc, mod, 0);
    if (!keyboard_hook_) keyboard_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &GlobalInputHook::keyboard_proc, mod, 0);

    controls_left_held_ = false;
    controls_right_held_ = false;
    if (controls_vk_ == VK_MENU) {
        controls_left_held_ = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        controls_right_held_ = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
    } else if (controls_vk_ == VK_CONTROL) {
        controls_left_held_ = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
        controls_right_held_ = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
    } else if (controls_vk_ == VK_SHIFT) {
        controls_left_held_ = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0;
        controls_right_held_ = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
    } else if (controls_vk_ != 0) {
        controls_left_held_ = is_vk_physically_down(controls_vk_);
    }
    if (cb_.on_alt_changed) {
        cb_.on_alt_changed(controls_left_held_ || controls_right_held_);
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

    bool had_alt = controls_left_held_ || controls_right_held_;
    controls_left_held_ = false;
    controls_right_held_ = false;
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

bool GlobalInputHook::is_pure_modifier_vk(uint32_t vk) {
    switch (vk) {
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
            return true;
        default:
            return false;
    }
}

bool GlobalInputHook::matches_vk(DWORD hook_vk, uint32_t target_vk) {
    if (target_vk == 0) return false;
    if (target_vk == VK_MENU) return hook_vk == VK_LMENU || hook_vk == VK_RMENU || hook_vk == VK_MENU;
    if (target_vk == VK_CONTROL) return hook_vk == VK_LCONTROL || hook_vk == VK_RCONTROL || hook_vk == VK_CONTROL;
    if (target_vk == VK_SHIFT) return hook_vk == VK_LSHIFT || hook_vk == VK_RSHIFT || hook_vk == VK_SHIFT;
    if (target_vk == VK_LWIN || target_vk == VK_RWIN) return hook_vk == VK_LWIN || hook_vk == VK_RWIN;
    return hook_vk == target_vk;
}

bool GlobalInputHook::is_vk_physically_down(uint32_t target_vk) {
    if (target_vk == 0) return false;
    if (target_vk == VK_MENU) {
        return ((GetAsyncKeyState(VK_LMENU) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_RMENU) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    }
    if (target_vk == VK_CONTROL) {
        return ((GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
    }
    if (target_vk == VK_SHIFT) {
        return ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
    }
    if (target_vk == VK_LWIN || target_vk == VK_RWIN) {
        return ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
    }
    return (GetAsyncKeyState(static_cast<int>(target_vk)) & 0x8000) != 0;
}

bool GlobalInputHook::is_space_drag_modifier_down() const {
    if (drag_vk_ == 0) return false;
    if (cb_.can_intercept_space && !cb_.can_intercept_space()) return false;

    if (is_pure_modifier_vk(drag_vk_)) {
        return is_vk_physically_down(drag_vk_);
    }

    bool key_down = (space_held_ && !space_replayed_) || is_vk_physically_down(drag_vk_);
    if (!key_down) return false;
    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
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

void GlobalInputHook::replay_key_tap(uint32_t vk) {
    WORD sc = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = static_cast<WORD>(vk);
    inputs[0].ki.wScan = sc;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = static_cast<WORD>(vk);
    inputs[1].ki.wScan = sc;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void GlobalInputHook::replay_key_and_next(uint32_t vk, const KBDLLHOOKSTRUCT& kb) {
    WORD key_sc = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    INPUT inputs[3]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = static_cast<WORD>(vk);
    inputs[0].ki.wScan = key_sc;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = static_cast<WORD>(vk);
    inputs[1].ki.wScan = key_sc;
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

        // Passively observe configured controls-key state for TileChrome buttons (never swallow)
        if ((is_down || is_up) && self->controls_vk_ != 0 && matches_vk(kb->vkCode, self->controls_vk_)) {
            bool prev_ctrl = self->controls_left_held_ || self->controls_right_held_;
            if (kb->vkCode == VK_LMENU || kb->vkCode == VK_LCONTROL || kb->vkCode == VK_LSHIFT || kb->vkCode == VK_LWIN) {
                self->controls_left_held_ = is_down;
            } else if (kb->vkCode == VK_RMENU || kb->vkCode == VK_RCONTROL || kb->vkCode == VK_RSHIFT || kb->vkCode == VK_RWIN) {
                self->controls_right_held_ = is_down;
            } else {
                self->controls_left_held_ = is_down;
                self->controls_right_held_ = is_down;
            }
            bool cur_ctrl = self->controls_left_held_ || self->controls_right_held_;
            if (cur_ctrl != prev_ctrl && self->cb_.on_alt_changed) {
                self->cb_.on_alt_changed(cur_ctrl);
            }
        }

        // Always pass through injected keys (including our own single-tap replay)
        if ((kb->flags & LLKHF_INJECTED) != 0) {
            return CallNextHookEx(self->keyboard_hook_, code, wparam, lparam);
        }

        if (self->is_dragging_ && kb->vkCode == VK_ESCAPE && is_down) {
            self->is_dragging_ = false;
            if (self->cb_.on_drag_end) self->cb_.on_drag_end();
            return 1;
        }

        // Hold-vs-tap suppression only applies to non-modifier drag keys (like Space)
        if (self->drag_vk_ != 0 && !is_pure_modifier_vk(self->drag_vk_)) {
            if (matches_vk(kb->vkCode, self->drag_vk_)) {
                if (is_down) {
                    if (!self->space_held_) {
                        bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                        bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
                        bool can_intercept = !self->cb_.can_intercept_space || self->cb_.can_intercept_space();
                        if (!ctrl && !alt && can_intercept) {
                            self->space_held_ = true;
                            self->space_down_time_ = kb->time;
                            self->space_used_for_drag_ = false;
                            self->space_replayed_ = false;
                            return 1;
                        }
                    } else {
                        self->space_used_for_drag_ = true;
                        return 1;
                    }
                } else if (is_up && self->space_held_) {
                    DWORD elapsed = kb->time - self->space_down_time_;
                    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                    bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
                    bool should_tap = !ctrl && !alt && !self->space_used_for_drag_ && !self->space_replayed_ &&
                                      !self->is_dragging_ && elapsed < kSpaceTapMaxMs;
                    self->space_held_ = false;
                    self->space_used_for_drag_ = false;
                    self->space_replayed_ = false;
                    if (should_tap) {
                        replay_key_tap(self->drag_vk_);
                    }
                    return 1;
                }
            } else if (is_down && self->space_held_ && !self->is_dragging_ &&
                       !self->space_used_for_drag_ && !self->space_replayed_ &&
                       !is_modifier_or_control_vk(kb->vkCode)) {
                DWORD elapsed = kb->time - self->space_down_time_;
                if (elapsed < kSpaceTapMaxMs) {
                    self->space_replayed_ = true;
                    self->space_used_for_drag_ = true;
                    replay_key_and_next(self->drag_vk_, *kb);
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(self ? self->keyboard_hook_ : nullptr, code, wparam, lparam);
}

} // namespace overgrid
