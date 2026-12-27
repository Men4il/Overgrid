#pragma once

#include "core/types.hpp"
#include "core/theme.hpp"
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <d2d1_3.h>
#include <dwrite_3.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <functional>
#include <unordered_map>

namespace overgrid {

using Microsoft::WRL::ComPtr;

enum class FontStyleKey : uint32_t {
    Regular = 0,
    SemiBold = 1,
    Bold = 2,
    MonoBold = 3,
    MonoRegular = 4
};

/// Shared GPU graphics context for all DirectComposition windows (zero-copy DWM compositing).
class GpuContext {
public:
    GpuContext() = default;
    ~GpuContext() = default;

    bool initialize();
    bool handle_device_lost();
    void set_device_lifecycle_callbacks(std::function<void()> on_lost, std::function<void()> on_restored) {
        on_device_lost_ = std::move(on_lost);
        on_device_restored_ = std::move(on_restored);
    }

    ID3D11Device* d3d_device() const { return d3d_device_.Get(); }
    IDXGIDevice* dxgi_device() const { return dxgi_device_.Get(); }
    IDXGIFactory2* dxgi_factory() const { return dxgi_factory_.Get(); }
    ID2D1Factory3* d2d_factory() const { return d2d_factory_.Get(); }
    ID2D1Device2* d2d_device() const { return d2d_device_.Get(); }
    IDWriteFactory* dwrite_factory() const { return dwrite_factory_.Get(); }
    IDCompositionDevice* dcomp_device() const { return dcomp_device_.Get(); }

    IDWriteTextFormat* text_format(float size_dip, FontStyleKey style = FontStyleKey::Regular,
                                   DWRITE_TEXT_ALIGNMENT h_align = DWRITE_TEXT_ALIGNMENT_LEADING,
                                   DWRITE_PARAGRAPH_ALIGNMENT v_align = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                   bool wrap = false);

    // Cached 56x56 dot-grid GPU bitmap brush for ultra-fast backdrop rendering
    ID2D1BitmapBrush* dot_pattern_brush(ID2D1DeviceContext* dc, const ThemePalette& theme);

    // Cached edge-fused shell geometries (avoids rebuilding ID2D1PathGeometry every frame)
    bool edge_shell_geometries(RectF body, int edge_index, float r, float e,
                               ID2D1PathGeometry** fill_out, ID2D1PathGeometry** stroke_out);

    void commit_dcomp() {
        if (dcomp_device_) dcomp_device_->Commit();
    }

    uint64_t device_generation() const { return device_gen_; }

private:
    ComPtr<ID3D11Device> d3d_device_;
    ComPtr<ID3D11DeviceContext> d3d_context_;
    ComPtr<IDXGIDevice> dxgi_device_;
    ComPtr<IDXGIFactory2> dxgi_factory_;
    ComPtr<ID2D1Factory3> d2d_factory_;
    ComPtr<ID2D1Device2> d2d_device_;
    ComPtr<IDWriteFactory> dwrite_factory_;
    ComPtr<IDCompositionDevice> dcomp_device_;

    std::unordered_map<uint64_t, ComPtr<IDWriteTextFormat>> text_formats_;
    ComPtr<ID2D1BitmapBrush> dot_brush_;
    uint64_t dot_brush_theme_gen_ = 0;
    uint64_t dot_brush_dev_gen_ = 0;

    struct EdgeShellCache {
        RectF body{};
        int edge_index = -1;
        float r = 0.0f;
        float e = 0.0f;
        uint64_t dev_gen = 0;
        ComPtr<ID2D1PathGeometry> fill_geo;
        ComPtr<ID2D1PathGeometry> stroke_geo;
    } edge_shell_cache_;

    uint64_t device_gen_ = 1;
    std::function<void()> on_device_lost_;
    std::function<void()> on_device_restored_;
};

} // namespace overgrid
