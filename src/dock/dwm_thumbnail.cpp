#include "dock/dwm_thumbnail.hpp"
#include <algorithm>
#include <cmath>

namespace overgrid {

namespace {
constexpr const wchar_t* kThumbClass = L"OvergridNativeDwmThumb";
}

DwmThumbnailHost::DwmThumbnailHost(HINSTANCE hinst) : hinst_(hinst) {}

DwmThumbnailHost::~DwmThumbnailHost() {
    unregister();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void DwmThumbnailHost::ensure_created() {
    if (hwnd_) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(hinst_, kThumbClass, &wc)) {
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = hinst_;
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        wc.lpszClassName = kThumbClass;
        RegisterClassExW(&wc);
    }

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TOPMOST,
        kThumbClass,
        L"",
        WS_POPUP,
        -32000, -32000, 10, 10,
        nullptr, nullptr, hinst_, nullptr);
}

void DwmThumbnailHost::attach_source(HWND source_hwnd) {
    if (source_hwnd_ == source_hwnd && thumb_) return;
    unregister();
    source_hwnd_ = source_hwnd;
    ensure_created();
    register_thumbnail();
}

void DwmThumbnailHost::register_thumbnail() {
    if (!hwnd_ || !source_hwnd_ || !IsWindow(source_hwnd_)) return;
    if (FAILED(DwmRegisterThumbnail(hwnd_, source_hwnd_, &thumb_))) {
        thumb_ = nullptr;
    }
}

void DwmThumbnailHost::update_bounds_and_opacity(int x, int y, int w, int h, int opacity_percent, HWND insert_after) {
    if (w <= 4 || h <= 4 || opacity_percent <= 0) {
        hide();
        return;
    }
    ensure_created();
    if (!hwnd_) return;
    if (!thumb_ && source_hwnd_) register_thumbnail();

    int draw_x = x, draw_y = y, draw_w = w, draw_h = h;
    SIZE src_size{};
    if (thumb_ && SUCCEEDED(DwmQueryThumbnailSourceSize(thumb_, &src_size)) && src_size.cx > 0 && src_size.cy > 0) {
        double sx = static_cast<double>(w) / src_size.cx;
        double sy = static_cast<double>(h) / src_size.cy;
        double s = std::min(sx, sy);
        draw_w = std::max(8, static_cast<int>(std::lround(src_size.cx * s)));
        draw_h = std::max(8, static_cast<int>(std::lround(src_size.cy * s)));
        draw_x = x + (w - draw_w) / 2;
        draw_y = y + (h - draw_h) / 2;
    }

    if (!IsWindowVisible(hwnd_)) {
        last_alpha_ = -1;
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }

    SetWindowPos(hwnd_, insert_after ? insert_after : HWND_TOPMOST,
                 draw_x, draw_y, draw_w, draw_h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);

    BYTE alpha = static_cast<BYTE>(std::clamp<int>(static_cast<int>(std::lround(opacity_percent * 2.55)), 0, 255));
    if (last_alpha_ != alpha) {
        last_alpha_ = alpha;
        SetLayeredWindowAttributes(hwnd_, 0, alpha, LWA_ALPHA);
    }

    if (thumb_) {
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
        props.rcDestination = { 0, 0, draw_w, draw_h };
        props.opacity = 255;
        props.fVisible = TRUE;
        props.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(thumb_, &props);
    }
}

void DwmThumbnailHost::move_to_rect(int x, int y, int w, int h) {
    if (!hwnd_ || !IsWindowVisible(hwnd_)) return;
    int draw_x = x, draw_y = y, draw_w = w, draw_h = h;
    SIZE src_size{};
    if (thumb_ && SUCCEEDED(DwmQueryThumbnailSourceSize(thumb_, &src_size)) && src_size.cx > 0 && src_size.cy > 0) {
        double sx = static_cast<double>(w) / src_size.cx;
        double sy = static_cast<double>(h) / src_size.cy;
        double s = std::min(sx, sy);
        draw_w = std::max(8, static_cast<int>(std::lround(src_size.cx * s)));
        draw_h = std::max(8, static_cast<int>(std::lround(src_size.cy * s)));
        draw_x = x + (w - draw_w) / 2;
        draw_y = y + (h - draw_h) / 2;
    }
    SetWindowPos(hwnd_, nullptr, draw_x, draw_y, draw_w, draw_h, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void DwmThumbnailHost::hide() {
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void DwmThumbnailHost::unregister() {
    if (thumb_) {
        DwmUnregisterThumbnail(thumb_);
        thumb_ = nullptr;
    }
}

} // namespace overgrid
