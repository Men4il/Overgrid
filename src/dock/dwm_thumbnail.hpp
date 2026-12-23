#pragma once

#include <windows.h>
#include <dwmapi.h>

namespace overgrid {

/// Pure native Win32 click-through TopMost DWM Thumbnail host (replaces WinForms Form!).
/// Zero .NET/GDI+ overhead, true 0-100% LWA_ALPHA compositing.
class DwmThumbnailHost {
public:
    explicit DwmThumbnailHost(HINSTANCE hinst);
    ~DwmThumbnailHost();

    void attach_source(HWND source_hwnd);
    void update_bounds_and_opacity(int x, int y, int w, int h, int opacity_percent, HWND insert_after = HWND_TOPMOST);
    void move_to_rect(int x, int y, int w, int h);
    void hide();
    void unregister();

    HWND hwnd() const { return hwnd_; }
    bool is_visible() const { return hwnd_ && IsWindowVisible(hwnd_); }

private:
    void ensure_created();
    void register_thumbnail();

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND source_hwnd_ = nullptr;
    HTHUMBNAIL thumb_ = nullptr;
    int last_alpha_ = -1;
};

} // namespace overgrid
