#include "render/dcomp_window.hpp"
#include "render/ui_draw.hpp"
#include <algorithm>

namespace overgrid {

DCompWindow::DCompWindow(GpuContext& gpu) : gpu_(gpu) {}

DCompWindow::~DCompWindow() {
    destroy_window();
}

bool DCompWindow::create_window(HINSTANCE hinst, const wchar_t* class_name, const wchar_t* title,
                                DWORD style, DWORD ex_style, int x, int y, int w, int h, HWND parent) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(hinst, class_name, &wc)) {
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &DCompWindow::static_wnd_proc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = class_name;
        if (!RegisterClassExW(&wc)) return false;
    }

    phys_w_ = std::max(1, w);
    phys_h_ = std::max(1, h);

    // WS_EX_NOREDIRECTIONBITMAP eliminates the GDI redirection bitmap (key to zero-copy DirectComposition!)
    DWORD full_ex = ex_style | WS_EX_NOREDIRECTIONBITMAP;
    hwnd_ = CreateWindowExW(
        full_ex,
        class_name,
        title,
        style,
        x, y, phys_w_, phys_h_,
        parent,
        nullptr,
        hinst,
        this);

    if (!hwnd_) return false;

    UINT dpi = GetDpiForWindow(hwnd_);
    dpi_scale_ = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
    dirty_ = true;
    // Lazy GPU swapchain allocation: created on first visible render_if_needed() to save VRAM for hidden popups
    return true;
}

void DCompWindow::destroy_window() {
    release_gpu_resources();
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
}

void DCompWindow::show(bool activate) {
    if (!hwnd_) return;
    ShowWindow(hwnd_, activate ? SW_SHOW : SW_SHOWNOACTIVATE);
    dirty_ = true;
}

void DCompWindow::hide() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_HIDE);
}

void DCompWindow::set_bounds(int x, int y, int w, int h, float dpi_scale, HWND insert_after) {
    if (!hwnd_) return;
    w = std::max(1, w);
    h = std::max(1, h);
    dpi_scale_ = dpi_scale > 0.1f ? dpi_scale : 1.0f;

    bool size_changed = (w != phys_w_ || h != phys_h_);
    phys_w_ = w;
    phys_h_ = h;

    UINT flags = SWP_NOACTIVATE;
    if (!insert_after) flags |= SWP_NOZORDER;
    SetWindowPos(hwnd_, insert_after, x, y, w, h, flags);

    if (size_changed && swapchain_) {
        resize_swapchain(w, h);
    }
    if (d2d_dc_) {
        d2d_dc_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
    }
    dirty_ = true;
}

void DCompWindow::set_click_through(bool click_through) {
    if (!hwnd_) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    // WS_EX_TRANSPARENT requires WS_EX_LAYERED for cross-process click-through on Win32/DComp windows
    LONG_PTR mask = WS_EX_LAYERED | WS_EX_TRANSPARENT;
    LONG_PTR next = click_through ? (ex | mask) : (ex & ~mask);
    if (next != ex) {
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, next);
    }
}

void DCompWindow::set_root_opacity(float opacity) {
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (std::fabs(opacity - root_opacity_) < 0.002f) return;
    root_opacity_ = opacity;
    apply_root_opacity();
}

void DCompWindow::apply_root_opacity() {
    if (!dcomp_root_visual_ || !gpu_.dcomp_device()) return;
    if (root_opacity_ >= 0.999f) {
        if (root_effect_group_) {
            dcomp_root_visual_->SetEffect(nullptr);
            root_effect_group_.Reset();
            gpu_.commit_dcomp();
        }
        return;
    }
    if (!root_effect_group_) {
        if (FAILED(gpu_.dcomp_device()->CreateEffectGroup(&root_effect_group_))) return;
        dcomp_root_visual_->SetEffect(root_effect_group_.Get());
    }
    root_effect_group_->SetOpacity(root_opacity_);
    gpu_.commit_dcomp();
}

void DCompWindow::release_gpu_resources() {
    if (d2d_dc_) d2d_dc_->SetTarget(nullptr);
    solid_brush_.Reset();
    target_bitmap_.Reset();
    d2d_dc_.Reset();
    root_effect_group_.Reset();
    surface_over_layer_.Reset();
    dcomp_visual_.Reset();
    surface_under_layer_.Reset();
    dcomp_root_visual_.Reset();
    dcomp_target_.Reset();
    swapchain_.Reset();
    bound_device_gen_ = 0;
}

bool DCompWindow::ensure_gpu_resources() {
    if (!hwnd_ || !gpu_.d2d_device() || !gpu_.dxgi_factory() || !gpu_.dcomp_device()) return false;
    if (swapchain_ && d2d_dc_ && target_bitmap_ && bound_device_gen_ == gpu_.device_generation()) {
        return true;
    }

    release_gpu_resources();

    if (FAILED(gpu_.d2d_device()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2d_dc_))) {
        return false;
    }
    d2d_dc_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
    d2d_dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    d2d_dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &solid_brush_);

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = static_cast<UINT>(std::max(1, phys_w_));
    scd.Height = static_cast<UINT>(std::max(1, phys_h_));
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    scd.Scaling = DXGI_SCALING_STRETCH;

    if (FAILED(gpu_.dxgi_factory()->CreateSwapChainForComposition(gpu_.dxgi_device(), &scd, nullptr, &swapchain_))) {
        release_gpu_resources();
        return false;
    }

    ComPtr<IDXGISurface> surface;
    if (FAILED(swapchain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) {
        release_gpu_resources();
        return false;
    }

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * dpi_scale_,
        96.0f * dpi_scale_);

    if (FAILED(d2d_dc_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &target_bitmap_))) {
        release_gpu_resources();
        return false;
    }
    d2d_dc_->SetTarget(target_bitmap_.Get());

    if (FAILED(gpu_.dcomp_device()->CreateTargetForHwnd(hwnd_, TRUE, &dcomp_target_))) {
        release_gpu_resources();
        return false;
    }
    if (FAILED(gpu_.dcomp_device()->CreateVisual(&dcomp_root_visual_)) ||
        FAILED(gpu_.dcomp_device()->CreateVisual(&surface_under_layer_)) ||
        FAILED(gpu_.dcomp_device()->CreateVisual(&dcomp_visual_)) ||
        FAILED(gpu_.dcomp_device()->CreateVisual(&surface_over_layer_))) {
        release_gpu_resources();
        return false;
    }
    dcomp_visual_->SetContent(swapchain_.Get());
    dcomp_root_visual_->AddVisual(surface_under_layer_.Get(), FALSE, nullptr);
    dcomp_root_visual_->AddVisual(dcomp_visual_.Get(), TRUE, surface_under_layer_.Get());
    dcomp_root_visual_->AddVisual(surface_over_layer_.Get(), TRUE, dcomp_visual_.Get());
    dcomp_target_->SetRoot(dcomp_root_visual_.Get());
    apply_root_opacity();
    gpu_.dcomp_device()->Commit();

    bound_device_gen_ = gpu_.device_generation();
    on_dcomp_tree_recreated();
    dirty_ = true;
    return true;
}

bool DCompWindow::resize_swapchain(int w, int h) {
    if (!swapchain_ || !d2d_dc_) return ensure_gpu_resources();

    d2d_dc_->SetTarget(nullptr);
    target_bitmap_.Reset();

    HRESULT hr = swapchain_->ResizeBuffers(
        0,
        static_cast<UINT>(std::max(1, w)),
        static_cast<UINT>(std::max(1, h)),
        DXGI_FORMAT_UNKNOWN,
        0);

    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        gpu_.handle_device_lost();
        return ensure_gpu_resources();
    }
    if (FAILED(hr)) return false;

    ComPtr<IDXGISurface> surface;
    if (FAILED(swapchain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * dpi_scale_,
        96.0f * dpi_scale_);

    if (FAILED(d2d_dc_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &target_bitmap_))) return false;
    d2d_dc_->SetTarget(target_bitmap_.Get());
    d2d_dc_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
    return true;
}

bool DCompWindow::render_if_needed(bool force, bool* presented_out, bool auto_commit) {
    if (presented_out) *presented_out = false;
    if (rendering_ || !hwnd_ || !IsWindowVisible(hwnd_)) return true;
    if (!dirty_ && !force) return true;
    if (!ensure_gpu_resources()) return false;

    struct RenderGuard {
        bool& flag;
        explicit RenderGuard(bool& f) : flag(f) { flag = true; }
        ~RenderGuard() { flag = false; }
    } render_guard(rendering_);

    dirty_ = false;
    d2d_dc_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
    d2d_dc_->BeginDraw();
    d2d_dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2d_dc_->Clear(D2D1::ColorF(0, 0, 0, 0));

    {
        ui_draw::ScopedBrushCache brush_scope(d2d_dc_.Get(), solid_brush_.Get());
        on_render(d2d_dc_.Get(), dip_width(), dip_height());
    }

    HRESULT hr = d2d_dc_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        gpu_.handle_device_lost();
        ensure_gpu_resources();
        dirty_ = true;
        return false;
    }

    hr = swapchain_->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        gpu_.handle_device_lost();
        ensure_gpu_resources();
        dirty_ = true;
        return false;
    }

    if (presented_out) *presented_out = true;
    if (auto_commit) {
        gpu_.commit_dcomp();
    }
    return true;
}

LRESULT DCompWindow::handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) {
    if (msg == WM_WINDOWPOSCHANGING && lock_external_zorder_ && host_zorder_unlock_depth_ == 0 && hwnd_ && lparam) {
        auto* wp = reinterpret_cast<WINDOWPOS*>(lparam);
        wp->flags |= SWP_NOZORDER;
    }
    if (msg == WM_ERASEBKGND) {
        handled = true;
        return 1;
    }
    if (msg == WM_DPICHANGED) {
        UINT dpi = HIWORD(wparam);
        dpi_scale_ = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
        dirty_ = true;
    }
    handled = false;
    return 0;
}

LRESULT CALLBACK DCompWindow::static_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    DCompWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = reinterpret_cast<DCompWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<DCompWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        bool handled = false;
        LRESULT res = self->handle_message(msg, wparam, lparam, handled);
        if (handled) return res;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

} // namespace overgrid
