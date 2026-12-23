#include "render/gpu_context.hpp"
#include <cmath>

namespace overgrid {

bool GpuContext::initialize() {
    d3d_device_.Reset();
    d3d_context_.Reset();
    dxgi_device_.Reset();
    dxgi_factory_.Reset();
    d2d_factory_.Reset();
    d2d_device_.Reset();
    dcomp_device_.Reset();
    dot_brush_.Reset();

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        levels,
        ARRAYSIZE(levels),
        D3D11_SDK_VERSION,
        &d3d_device_,
        nullptr,
        &d3d_context_);

    if (FAILED(hr)) {
        // Fallback to WARP software rasterizer if no hardware GPU is available (e.g. headless VM)
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            flags,
            levels,
            ARRAYSIZE(levels),
            D3D11_SDK_VERSION,
            &d3d_device_,
            nullptr,
            &d3d_context_);
        if (FAILED(hr)) return false;
    }

    if (FAILED(d3d_device_.As(&dxgi_device_))) return false;

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgi_device_->GetAdapter(&adapter))) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgi_factory_)))) return false;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory3), &opts,
                                 reinterpret_cast<void**>(d2d_factory_.GetAddressOf())))) {
        return false;
    }

    if (FAILED(d2d_factory_->CreateDevice(dxgi_device_.Get(), &d2d_device_))) return false;

    if (!dwrite_factory_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf())))) {
            return false;
        }
    }

    if (FAILED(DCompositionCreateDevice(dxgi_device_.Get(), IID_PPV_ARGS(&dcomp_device_)))) {
        return false;
    }

    ++device_gen_;
    return true;
}

bool GpuContext::handle_device_lost() {
    return initialize();
}

IDWriteTextFormat* GpuContext::text_format(float size_dip, FontStyleKey style,
                                           DWRITE_TEXT_ALIGNMENT h_align,
                                           DWRITE_PARAGRAPH_ALIGNMENT v_align,
                                           bool wrap) {
    uint32_t sz_key = static_cast<uint32_t>(std::lround(size_dip * 4.0f));
    uint64_t key = (static_cast<uint64_t>(sz_key) << 24)
                 | (static_cast<uint64_t>(static_cast<uint32_t>(style)) << 16)
                 | (static_cast<uint64_t>(static_cast<uint32_t>(h_align)) << 8)
                 | (static_cast<uint64_t>(static_cast<uint32_t>(v_align)) << 2)
                 | (wrap ? 1ULL : 0ULL);

    if (auto it = text_formats_.find(key); it != text_formats_.end()) {
        return it->second.Get();
    }

    const wchar_t* family = L"Segoe UI";
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    switch (style) {
        case FontStyleKey::Regular: family = L"Segoe UI"; weight = DWRITE_FONT_WEIGHT_NORMAL; break;
        case FontStyleKey::SemiBold: family = L"Segoe UI"; weight = DWRITE_FONT_WEIGHT_SEMI_BOLD; break;
        case FontStyleKey::Bold: family = L"Segoe UI"; weight = DWRITE_FONT_WEIGHT_BOLD; break;
        case FontStyleKey::MonoBold: family = L"Consolas"; weight = DWRITE_FONT_WEIGHT_BOLD; break;
        case FontStyleKey::MonoRegular: family = L"Consolas"; weight = DWRITE_FONT_WEIGHT_NORMAL; break;
    }

    ComPtr<IDWriteTextFormat> fmt;
    HRESULT hr = dwrite_factory_->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        size_dip,
        L"ru-ru",
        &fmt);
    if (FAILED(hr)) return nullptr;

    fmt->SetTextAlignment(h_align);
    fmt->SetParagraphAlignment(v_align);
    fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);

    if (!wrap) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis))) {
            fmt->SetTrimming(&trimming, ellipsis.Get());
        }
    }

    auto* raw = fmt.Get();
    text_formats_.emplace(key, std::move(fmt));
    return raw;
}

ID2D1BitmapBrush* GpuContext::dot_pattern_brush(ID2D1DeviceContext* dc, const ThemePalette& theme) {
    if (dot_brush_ && dot_brush_theme_gen_ == theme.generation() && dot_brush_dev_gen_ == device_gen_) {
        return dot_brush_.Get();
    }

    dot_brush_.Reset();
    if (!dc) return nullptr;

    // Render one 56x56 tile onto a tiny offscreen GPU bitmap (cached forever until theme changes)
    ComPtr<ID2D1BitmapRenderTarget> rt;
    HRESULT hr = dc->CreateCompatibleRenderTarget(D2D1::SizeF(56.0f, 56.0f), &rt);
    if (FAILED(hr)) return nullptr;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    ComPtr<ID2D1SolidColorBrush> dot_fill;
    if (SUCCEEDED(rt->CreateSolidColorBrush(theme.dot_pattern.d2d(), &dot_fill))) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(28.0f, 28.0f), 1.0f, 1.0f), dot_fill.Get());
    }
    if (FAILED(rt->EndDraw())) return nullptr;

    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt->GetBitmap(&bmp))) return nullptr;

    D2D1_BITMAP_BRUSH_PROPERTIES props = D2D1::BitmapBrushProperties(
        D2D1_EXTEND_MODE_WRAP,
        D2D1_EXTEND_MODE_WRAP,
        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    if (FAILED(dc->CreateBitmapBrush(bmp.Get(), props, &dot_brush_))) return nullptr;

    dot_brush_theme_gen_ = theme.generation();
    dot_brush_dev_gen_ = device_gen_;
    return dot_brush_.Get();
}

} // namespace overgrid
