#pragma once

#include "render/gpu_context.hpp"
#include <windows.h>

namespace overgrid {

/// Base class for zero-copy GPU-composited transparent windows using WS_EX_NOREDIRECTIONBITMAP
/// + DXGI flip-model premultiplied-alpha swapchain + DirectComposition + Direct2D.
class DCompWindow {
public:
    explicit DCompWindow(GpuContext& gpu);
    virtual ~DCompWindow();

    bool create_window(HINSTANCE hinst, const wchar_t* class_name, const wchar_t* title,
                       DWORD style, DWORD ex_style, int x, int y, int w, int h, HWND parent = nullptr);

    void destroy_window();
    void show(bool activate = false);
    void hide();
    void set_bounds(int x, int y, int w, int h, float dpi_scale, HWND insert_after = nullptr);
    void set_click_through(bool click_through);

    // When enabled, WM_WINDOWPOSCHANGING adds SWP_NOZORDER unless the host Z-order
    // manager explicitly unlocks it via ScopedZOrderUnlock / allow_host_zorder_change().
    void set_lock_external_zorder(bool lock) { lock_external_zorder_ = lock; }
    void allow_host_zorder_change() { ++host_zorder_unlock_depth_; }
    void disallow_host_zorder_change() {
        if (host_zorder_unlock_depth_ > 0) --host_zorder_unlock_depth_;
    }
    bool is_host_zorder_unlocked() const { return host_zorder_unlock_depth_ > 0; }

    HWND hwnd() const { return hwnd_; }
    bool is_visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    int phys_width() const { return phys_w_; }
    int phys_height() const { return phys_h_; }
    float dip_width() const { return static_cast<float>(phys_w_) / dpi_scale_; }
    float dip_height() const { return static_cast<float>(phys_h_) / dpi_scale_; }
    float dpi_scale() const { return dpi_scale_; }

    void invalidate() { dirty_ = true; }
    bool is_dirty() const { return dirty_; }
    void set_root_opacity(float opacity);

    // Renders a frame if dirty (or forced). Returns false if device was lost and recreated.
    // Set auto_commit = false to batch multiple window presents into a single DirectComposition Commit().
    bool render_if_needed(bool force = false, bool* presented_out = nullptr, bool auto_commit = true);

protected:
    virtual void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) = 0;
    virtual LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled);
    virtual void on_dcomp_tree_recreated() {}
    void release_gpu_resources();
    bool ensure_gpu_resources();

    IDCompositionVisual* dcomp_root_visual() const { return dcomp_root_visual_.Get(); }
    IDCompositionVisual* surface_under_layer() const { return surface_under_layer_.Get(); }
    IDCompositionVisual* surface_over_layer() const { return surface_over_layer_.Get(); }

    GpuContext& gpu_;
    HWND hwnd_ = nullptr;
    int phys_w_ = 0;
    int phys_h_ = 0;
    float dpi_scale_ = 1.0f;
    bool dirty_ = true;
    bool rendering_ = false;

private:
    static LRESULT CALLBACK static_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    bool resize_swapchain(int w, int h);
    void apply_root_opacity();

    ComPtr<IDXGISwapChain1> swapchain_;
    ComPtr<ID2D1DeviceContext> d2d_dc_;
    ComPtr<ID2D1Bitmap1> target_bitmap_;
    ComPtr<ID2D1SolidColorBrush> solid_brush_;
    ComPtr<IDCompositionTarget> dcomp_target_;
    ComPtr<IDCompositionVisual> dcomp_root_visual_;
    ComPtr<IDCompositionVisual> surface_under_layer_;
    ComPtr<IDCompositionVisual> dcomp_visual_;
    ComPtr<IDCompositionVisual> surface_over_layer_;
    ComPtr<IDCompositionEffectGroup> root_effect_group_;
    float root_opacity_ = 1.0f;
    uint64_t bound_device_gen_ = 0;
    bool lock_external_zorder_ = false;
    int host_zorder_unlock_depth_ = 0;
};

} // namespace overgrid
