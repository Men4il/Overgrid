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
}

void GlobalInputHook::uninstall() {
    if (is_dragging_) {
        is_dragging_ = false;
        if (cb_.on_drag_end) cb_.on_drag_end();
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

bool GlobalInputHook::is_space_drag_modifier_down() {
    if ((GetAsyncKeyState(VK_SPACE) & 0x8000) == 0) return false;
    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    return !ctrl && !alt;
}

LRESULT CALLBACK GlobalInputHook::mouse_proc(int code, WPARAM wparam, LPARAM lparam) {
    auto* self = s_instance_;
    if (code >= 0 && self) {
        auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
        if (wparam == WM_LBUTTONDOWN && !self->is_dragging_) {
            if ((info->flags & LLMHF_INJECTED) == 0 && is_space_drag_modifier_down()) {
                if (self->cb_.try_start_drag && self->cb_.try_start_drag(info->pt.x, info->pt.y)) {
                    self->is_dragging_ = true;
                    return 1;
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
    if (code >= 0 && self && self->is_dragging_) {
        auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam);
        if (kb->vkCode == VK_SPACE && (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN)) {
            return 1;
        }
        if (kb->vkCode == VK_ESCAPE && wparam == WM_KEYDOWN) {
            self->is_dragging_ = false;
            if (self->cb_.on_drag_end) self->cb_.on_drag_end();
            return 1;
        }
    }
    return CallNextHookEx(self ? self->keyboard_hook_ : nullptr, code, wparam, lparam);
}

} // namespace overgrid
