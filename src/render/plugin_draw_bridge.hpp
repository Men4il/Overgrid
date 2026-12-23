#pragma once

#include "overgrid_plugin_sdk.h"
#include "render/gpu_context.hpp"
#include "render/ui_draw.hpp"
#include "core/theme.hpp"
#include <d2d1_3.h>
#include <wrl/client.h>
#include <algorithm>
#include <unordered_map>
#include <vector>

namespace overgrid {

/// Reusable per-window GPU cache for plugin bitmaps & stroke styles (zero per-frame allocations).
struct PluginDrawCache {
    uint64_t device_gen = 0;
    ComPtr<ID2D1StrokeStyle> round_stroke;
    std::unordered_map<uint64_t, ComPtr<ID2D1Bitmap>> bitmaps;

    void ensure_valid(uint64_t cur_gen) {
        if (device_gen != cur_gen) {
            round_stroke.Reset();
            bitmaps.clear();
            device_gen = cur_gen;
        }
    }

    ID2D1StrokeStyle* get_round_stroke(GpuContext& gpu) {
        if (!round_stroke && gpu.d2d_factory()) {
            D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,
                D2D1_LINE_JOIN_ROUND);
            gpu.d2d_factory()->CreateStrokeStyle(props, nullptr, 0, &round_stroke);
        }
        return round_stroke.Get();
    }

    ID2D1Bitmap* get_or_create_bitmap(ID2D1DeviceContext* dc, uint64_t key,
                                      const uint8_t* bgra, int w, int h) {
        if (!dc || key == 0 || !bgra || w <= 0 || h <= 0) return nullptr;
        auto it = bitmaps.find(key);
        if (it != bitmaps.end() && it->second) return it->second.Get();

        if (bitmaps.size() >= 24) {
            bitmaps.clear();
        }

        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        // Convert straight BGRA to premultiplied BGRA safely (or copy directly for opaque art)
        std::vector<uint8_t> premul(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = bgra[i * 4 + 0];
            uint8_t g = bgra[i * 4 + 1];
            uint8_t r = bgra[i * 4 + 2];
            uint8_t a = bgra[i * 4 + 3];
            if (a == 255) {
                premul[i * 4 + 0] = b;
                premul[i * 4 + 1] = g;
                premul[i * 4 + 2] = r;
                premul[i * 4 + 3] = 255;
            } else {
                premul[i * 4 + 0] = static_cast<uint8_t>((static_cast<uint32_t>(b) * a) / 255u);
                premul[i * 4 + 1] = static_cast<uint8_t>((static_cast<uint32_t>(g) * a) / 255u);
                premul[i * 4 + 2] = static_cast<uint8_t>((static_cast<uint32_t>(r) * a) / 255u);
                premul[i * 4 + 3] = a;
            }
        }
        ComPtr<ID2D1Bitmap> bmp;
        if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)),
                                       premul.data(), static_cast<UINT32>(w * 4), props, &bmp)) && bmp) {
            bitmaps[key] = bmp;
            return bmp.Get();
        }
        return nullptr;
    }
};

struct PluginDrawBridge {
    ID2D1DeviceContext* dc = nullptr;
    GpuContext* gpu = nullptr;
    const ThemePalette* theme = nullptr;
    PluginDrawCache* cache = nullptr;
    float origin_x = 0.0f;
    float origin_y = 0.0f;
    bool anim_requested = false;

    static void fill_rr(void* ctx, float x, float y, float w, float h, float r, uint32_t argb) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        ui_draw::fill_rounded_rect(b->dc, { b->origin_x + x, b->origin_y + y, w, h }, r, ColorF::from_argb(argb));
    }

    static void stroke_rr(void* ctx, float x, float y, float w, float h, float r, float t, uint32_t argb) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        ui_draw::stroke_rounded_rect(b->dc, { b->origin_x + x, b->origin_y + y, w, h }, r, t, ColorF::from_argb(argb));
    }

    static void draw_txt(void* ctx, const char* txt, float x, float y, float w, float h,
                         float sz, int bold, int mono, int ch, int cv, uint32_t argb) {
        if (!txt) return;
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        FontStyleKey fs = mono ? (bold ? FontStyleKey::MonoBold : FontStyleKey::MonoRegular)
                               : (bold ? FontStyleKey::Bold : FontStyleKey::Regular);
        DWRITE_TEXT_ALIGNMENT ha = ch ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING;
        DWRITE_PARAGRAPH_ALIGNMENT va = cv ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
        ui_draw::draw_text(b->dc, *b->gpu, txt, { b->origin_x + x, b->origin_y + y, w, h },
                           sz, ColorF::from_argb(argb), fs, ha, va, false);
    }

    static uint32_t theme_col(void* ctx, const char* token) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        return b->theme->get_token(token ? token : "").to_argb();
    }

    static void req_anim(void* ctx) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        b->anim_requested = true;
    }

    static void draw_ln(void* ctx, float x1, float y1, float x2, float y2, float thickness, uint32_t argb) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        ComPtr<ID2D1SolidColorBrush> br;
        if (FAILED(b->dc->CreateSolidColorBrush(ColorF::from_argb(argb).d2d(), &br))) return;
        ID2D1StrokeStyle* ss = b->cache ? b->cache->get_round_stroke(*b->gpu) : nullptr;
        b->dc->DrawLine(D2D1::Point2F(b->origin_x + x1, b->origin_y + y1),
                        D2D1::Point2F(b->origin_x + x2, b->origin_y + y2),
                        br.Get(), thickness, ss);
    }

    static void fill_circ(void* ctx, float cx, float cy, float r, uint32_t argb) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        ui_draw::fill_circle(b->dc, { b->origin_x + cx, b->origin_y + cy }, r, ColorF::from_argb(argb));
    }

    static void stroke_circ(void* ctx, float cx, float cy, float r, float thickness, uint32_t argb) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        ComPtr<ID2D1SolidColorBrush> br;
        if (FAILED(b->dc->CreateSolidColorBrush(ColorF::from_argb(argb).d2d(), &br))) return;
        b->dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(b->origin_x + cx, b->origin_y + cy), r, r), br.Get(), thickness);
    }

    static void fill_poly(void* ctx, const float* xy, int count, uint32_t argb) {
        if (!xy || count < 3) return;
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b->gpu || !b->gpu->d2d_factory()) return;
        ComPtr<ID2D1PathGeometry> geo;
        if (FAILED(b->gpu->d2d_factory()->CreatePathGeometry(&geo))) return;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(&sink))) return;
        sink->BeginFigure(D2D1::Point2F(b->origin_x + xy[0], b->origin_y + xy[1]), D2D1_FIGURE_BEGIN_FILLED);
        for (int i = 1; i < count; ++i) {
            sink->AddLine(D2D1::Point2F(b->origin_x + xy[i * 2], b->origin_y + xy[i * 2 + 1]));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(sink->Close())) return;
        ComPtr<ID2D1SolidColorBrush> br;
        if (FAILED(b->dc->CreateSolidColorBrush(ColorF::from_argb(argb).d2d(), &br))) return;
        b->dc->FillGeometry(geo.Get(), br.Get());
    }

    static void fill_grad_rr(void* ctx, float x, float y, float w, float h, float r,
                             uint32_t argb_start, uint32_t argb_end, int horizontal) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (w <= 0.0f || h <= 0.0f) return;
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, ColorF::from_argb(argb_start).d2d() },
            { 1.0f, ColorF::from_argb(argb_end).d2d() }
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        if (FAILED(b->dc->CreateGradientStopCollection(stops, 2, &coll))) return;
        float x0 = b->origin_x + x;
        float y0 = b->origin_y + y;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(x0, y0),
            horizontal ? D2D1::Point2F(x0 + w, y0) : D2D1::Point2F(x0, y0 + h));
        ComPtr<ID2D1LinearGradientBrush> br;
        if (FAILED(b->dc->CreateLinearGradientBrush(props, coll.Get(), &br))) return;
        b->dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x0, y0, x0 + w, y0 + h), r, r), br.Get());
    }

    static void draw_img(void* ctx, uint64_t cache_key, const uint8_t* bgra, int img_w, int img_h,
                         float x, float y, float w, float h, float corner_radius, float opacity) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b->cache || !bgra || img_w <= 0 || img_h <= 0 || w <= 0.0f || h <= 0.0f || opacity <= 0.01f) return;
        ID2D1Bitmap* bmp = b->cache->get_or_create_bitmap(b->dc, cache_key, bgra, img_w, img_h);
        if (!bmp) return;

        ComPtr<ID2D1BitmapBrush> br;
        D2D1_BITMAP_BRUSH_PROPERTIES bprops = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        D2D1_BRUSH_PROPERTIES props = D2D1::BrushProperties(std::clamp(opacity, 0.0f, 1.0f));
        if (FAILED(b->dc->CreateBitmapBrush(bmp, bprops, props, &br))) return;

        // Center-crop scale (aspect-fill) into (x, y, w, h)
        float sx = w / static_cast<float>(img_w);
        float sy = h / static_cast<float>(img_h);
        float sc = std::max(sx, sy);
        float dw = static_cast<float>(img_w) * sc;
        float dh = static_cast<float>(img_h) * sc;
        float ox = b->origin_x + x + (w - dw) * 0.5f;
        float oy = b->origin_y + y + (h - dh) * 0.5f;
        br->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));

        float x0 = b->origin_x + x;
        float y0 = b->origin_y + y;
        b->dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x0, y0, x0 + w, y0 + h), corner_radius, corner_radius), br.Get());
    }

    OvergridDrawApi build_api(float local_hover_x, float local_hover_y, double now) {
        OvergridDrawApi api{};
        api.internal_ctx = this;
        api.fill_rounded_rect = &fill_rr;
        api.stroke_rounded_rect = &stroke_rr;
        api.draw_text = &draw_txt;
        api.get_theme_color = &theme_col;
        api.hover_x = local_hover_x;
        api.hover_y = local_hover_y;
        api.now_sec = now;
        api.request_anim_frame = &req_anim;
        api.draw_line = &draw_ln;
        api.fill_circle = &fill_circ;
        api.stroke_circle = &stroke_circ;
        api.fill_polygon = &fill_poly;
        api.fill_gradient_rounded_rect = &fill_grad_rr;
        api.draw_bgra_image = &draw_img;
        return api;
    }
};

} // namespace overgrid
