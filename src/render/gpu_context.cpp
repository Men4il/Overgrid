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
    edge_shell_cache_.fill_geo.Reset();
    edge_shell_cache_.stroke_geo.Reset();
    edge_shell_cache_.dev_gen = 0;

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

    // Enable thread-safe D3D11 device access so SDK v4 GPU plugins can safely share ID3D11Device
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(d3d_device_.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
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
    if (on_device_lost_) {
        on_device_lost_();
    }
    bool ok = initialize();
    if (ok && on_device_restored_) {
        on_device_restored_();
    }
    return ok;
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

bool GpuContext::edge_shell_geometries(RectF body, int edge_index, float r, float e,
                                       ID2D1PathGeometry** fill_out, ID2D1PathGeometry** stroke_out) {
    if (!d2d_factory_ || !fill_out || !stroke_out) return false;

    auto near_eq = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    if (edge_shell_cache_.fill_geo && edge_shell_cache_.stroke_geo &&
        edge_shell_cache_.dev_gen == device_gen_ &&
        edge_shell_cache_.edge_index == edge_index &&
        near_eq(edge_shell_cache_.body.x, body.x) &&
        near_eq(edge_shell_cache_.body.y, body.y) &&
        near_eq(edge_shell_cache_.body.w, body.w) &&
        near_eq(edge_shell_cache_.body.h, body.h) &&
        near_eq(edge_shell_cache_.r, r) &&
        near_eq(edge_shell_cache_.e, e)) {
        *fill_out = edge_shell_cache_.fill_geo.Get();
        *stroke_out = edge_shell_cache_.stroke_geo.Get();
        return true;
    }

    ComPtr<ID2D1PathGeometry> fill_geo;
    ComPtr<ID2D1PathGeometry> stroke_geo;
    if (FAILED(d2d_factory_->CreatePathGeometry(&fill_geo))) return false;
    if (FAILED(d2d_factory_->CreatePathGeometry(&stroke_geo))) return false;

    ComPtr<ID2D1GeometrySink> fsink, ssink;
    if (FAILED(fill_geo->Open(&fsink)) || FAILED(stroke_geo->Open(&ssink))) return false;

    auto add_arc = [](ID2D1GeometrySink* sink, float x, float y, float rad, D2D1_SWEEP_DIRECTION dir) {
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(x, y),
            D2D1::SizeF(rad, rad),
            0.0f,
            dir,
            D2D1_ARC_SIZE_SMALL));
    };

    float L = body.x, T = body.y, R = body.right(), B = body.bottom();
    auto emit_contour = [&](ID2D1GeometrySink* sink, bool closed) {
        switch (edge_index) {
            case 0: {
                sink->BeginFigure(D2D1::Point2F(L - e, T), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, L, T + e, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L, B - r));
                add_arc(sink, L + r, B, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - r, B));
                add_arc(sink, R, B - r, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R, T + e));
                add_arc(sink, R + e, T, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
            case 1: {
                sink->BeginFigure(D2D1::Point2F(L - e, B), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, L, B - e, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L, T + r));
                add_arc(sink, L + r, T, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - r, T));
                add_arc(sink, R, T + r, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R, B - e));
                add_arc(sink, R + e, B, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
            case 2: {
                sink->BeginFigure(D2D1::Point2F(L, T - e), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, L + e, T, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - r, T));
                add_arc(sink, R, T + r, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R, B - r));
                add_arc(sink, R - r, B, r, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L + e, B));
                add_arc(sink, L, B + e, e, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
            case 3: {
                sink->BeginFigure(D2D1::Point2F(R, T - e), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                add_arc(sink, R - e, T, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L + r, T));
                add_arc(sink, L, T + r, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(L, B - r));
                add_arc(sink, L + r, B, r, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(R - e, B));
                add_arc(sink, R, B + e, e, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                break;
            }
        }
    };

    emit_contour(fsink.Get(), true);
    emit_contour(ssink.Get(), false);
    if (FAILED(fsink->Close()) || FAILED(ssink->Close())) return false;

    edge_shell_cache_.body = body;
    edge_shell_cache_.edge_index = edge_index;
    edge_shell_cache_.r = r;
    edge_shell_cache_.e = e;
    edge_shell_cache_.dev_gen = device_gen_;
    edge_shell_cache_.fill_geo = std::move(fill_geo);
    edge_shell_cache_.stroke_geo = std::move(stroke_geo);

    *fill_out = edge_shell_cache_.fill_geo.Get();
    *stroke_out = edge_shell_cache_.stroke_geo.Get();
    return true;
}

} // namespace overgrid
