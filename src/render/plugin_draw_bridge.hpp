#pragma once

#include "overgrid_plugin_sdk.h"
#include "render/gpu_context.hpp"
#include "render/ui_draw.hpp"
#include "core/theme.hpp"
#include <d2d1_3.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

namespace overgrid {

/// Reusable per-window GPU cache for plugin bitmaps & stroke styles (zero per-frame allocations).
struct PluginDrawCache {
    static constexpr size_t kMaxCachedBitmaps = 256;

    struct BitmapEntry {
        ComPtr<ID2D1Bitmap> bmp;
        uint64_t last_used = 0;
    };

    uint64_t device_gen = 0;
    uint64_t lru_clock = 0;
    ComPtr<ID2D1StrokeStyle> round_stroke;
    std::unordered_map<uint64_t, BitmapEntry> bitmaps;

    void ensure_valid(uint64_t cur_gen) {
        if (device_gen != cur_gen) {
            round_stroke.Reset();
            bitmaps.clear();
            device_gen = cur_gen;
        }
    }

    void evict_bitmap(uint64_t key) {
        if (key == 0) return;
        bitmaps.erase(key);
    }

    void clear_bitmaps() {
        bitmaps.clear();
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
        if (!dc || key == 0) return nullptr;
        if (auto it = bitmaps.find(key); it != bitmaps.end() && it->second.bmp) {
            it->second.last_used = ++lru_clock;
            return it->second.bmp.Get();
        }
        // Cache miss with null pixels -> caller expected cache hit
        if (!bgra || w <= 0 || h <= 0) return nullptr;

        if (bitmaps.size() >= kMaxCachedBitmaps) {
            // Evict least-recently-used bitmap to keep VRAM bounded cleanly
            auto victim = bitmaps.begin();
            for (auto it = bitmaps.begin(); it != bitmaps.end(); ++it) {
                if (it->second.last_used < victim->second.last_used) {
                    victim = it;
                }
            }
            if (victim != bitmaps.end()) bitmaps.erase(victim);
        }

        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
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
            bitmaps[key] = { bmp, ++lru_clock };
            return bmp.Get();
        }
        return nullptr;
    }
};

struct PluginDrawBridge {
    static constexpr size_t kMaxClipDepth = 16;

    enum class ClipKind : uint8_t { AxisAligned, RoundedLayer };

    ID2D1DeviceContext* dc = nullptr;
    GpuContext* gpu = nullptr;
    const ThemePalette* theme = nullptr;
    PluginDrawCache* cache = nullptr;
    float origin_x = 0.0f;
    float origin_y = 0.0f;
    bool anim_requested = false;
    std::optional<OvergridCursorKind> requested_cursor;
    std::vector<ClipKind> clip_stack;

    ~PluginDrawBridge() {
        cleanup_clips();
    }

    void cleanup_clips() {
        while (!clip_stack.empty()) {
            ClipKind k = clip_stack.back();
            clip_stack.pop_back();
            if (!dc) continue;
            if (k == ClipKind::AxisAligned) dc->PopAxisAlignedClip();
            else dc->PopLayer();
        }
    }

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
        if (!b->cache || w <= 0.0f || h <= 0.0f || opacity <= 0.01f) return;
        ID2D1Bitmap* bmp = b->cache->get_or_create_bitmap(b->dc, cache_key, bgra, img_w, img_h);
        if (!bmp) return;

        D2D1_SIZE_F bmp_sz = bmp->GetSize();
        float bw = bmp_sz.width > 0.0f ? bmp_sz.width : static_cast<float>(img_w);
        float bh = bmp_sz.height > 0.0f ? bmp_sz.height : static_cast<float>(img_h);
        if (bw <= 0.0f || bh <= 0.0f) return;

        ComPtr<ID2D1BitmapBrush> br;
        D2D1_BITMAP_BRUSH_PROPERTIES bprops = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        D2D1_BRUSH_PROPERTIES props = D2D1::BrushProperties(std::clamp(opacity, 0.0f, 1.0f));
        if (FAILED(b->dc->CreateBitmapBrush(bmp, bprops, props, &br))) return;

        // Center-crop scale (aspect-fill) into (x, y, w, h)
        float sx = w / bw;
        float sy = h / bh;
        float sc = std::max(sx, sy);
        float dw = bw * sc;
        float dh = bh * sc;
        float ox = b->origin_x + x + (w - dw) * 0.5f;
        float oy = b->origin_y + y + (h - dh) * 0.5f;
        br->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));

        float x0 = b->origin_x + x;
        float y0 = b->origin_y + y;
        b->dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x0, y0, x0 + w, y0 + h), corner_radius, corner_radius), br.Get());
    }

    // --- SDK v4 Drawing Primitives ---

    static void push_clip_rr(void* ctx, float x, float y, float w, float h, float radius) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b || !b->dc || b->clip_stack.size() >= kMaxClipDepth) return;
        float x0 = b->origin_x + x;
        float y0 = b->origin_y + y;
        D2D1_RECT_F rc = D2D1::RectF(x0, y0, x0 + std::max(0.0f, w), y0 + std::max(0.0f, h));

        if (radius <= 0.5f || !b->gpu || !b->gpu->d2d_factory()) {
            b->dc->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            b->clip_stack.push_back(ClipKind::AxisAligned);
            return;
        }

        ComPtr<ID2D1RoundedRectangleGeometry> geo;
        if (FAILED(b->gpu->d2d_factory()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(rc, radius, radius), &geo))) {
            b->dc->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            b->clip_stack.push_back(ClipKind::AxisAligned);
            return;
        }

        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            rc,
            geo.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::IdentityMatrix(),
            1.0f,
            nullptr,
            D2D1_LAYER_OPTIONS1_NONE);
        b->dc->PushLayer(lp, nullptr);
        b->clip_stack.push_back(ClipKind::RoundedLayer);
    }

    static void pop_clip_fn(void* ctx) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b || !b->dc || b->clip_stack.empty()) return;
        ClipKind k = b->clip_stack.back();
        b->clip_stack.pop_back();
        if (k == ClipKind::AxisAligned) b->dc->PopAxisAlignedClip();
        else b->dc->PopLayer();
    }

    static void draw_img_rect(void* ctx, uint64_t cache_key, const uint8_t* bgra,
                              int img_w, int img_h,
                              float src_x, float src_y, float src_w, float src_h,
                              float dst_x, float dst_y, float dst_w, float dst_h,
                              float corner_radius, float opacity) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b || !b->dc || !b->cache || dst_w <= 0.0f || dst_h <= 0.0f || opacity <= 0.01f) return;
        ID2D1Bitmap* bmp = b->cache->get_or_create_bitmap(b->dc, cache_key, bgra, img_w, img_h);
        if (!bmp) return;

        D2D1_SIZE_F bmp_sz = bmp->GetSize();
        float bw = bmp_sz.width;
        float bh = bmp_sz.height;
        if (bw <= 0.0f || bh <= 0.0f) return;

        if (src_w <= 0.0f) { src_x = 0.0f; src_w = bw; }
        if (src_h <= 0.0f) { src_y = 0.0f; src_h = bh; }

        float x0 = b->origin_x + dst_x;
        float y0 = b->origin_y + dst_y;
        D2D1_RECT_F dst_rc = D2D1::RectF(x0, y0, x0 + dst_w, y0 + dst_h);
        D2D1_RECT_F src_rc = D2D1::RectF(src_x, src_y, src_x + src_w, src_y + src_h);
        float cl_op = std::clamp(opacity, 0.0f, 1.0f);

        if (corner_radius <= 0.5f) {
            b->dc->DrawBitmap(bmp, dst_rc, cl_op, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src_rc);
            return;
        }

        ComPtr<ID2D1BitmapBrush> br;
        D2D1_BITMAP_BRUSH_PROPERTIES bprops = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        D2D1_BRUSH_PROPERTIES props = D2D1::BrushProperties(cl_op);
        if (FAILED(b->dc->CreateBitmapBrush(bmp, bprops, props, &br))) return;

        float sx = dst_w / src_w;
        float sy = dst_h / src_h;
        br->SetTransform(
            D2D1::Matrix3x2F::Translation(-src_x, -src_y) *
            D2D1::Matrix3x2F::Scale(sx, sy) *
            D2D1::Matrix3x2F::Translation(x0, y0));
        b->dc->FillRoundedRectangle(D2D1::RoundedRect(dst_rc, corner_radius, corner_radius), br.Get());
    }

    static void measure_txt(void* ctx, const char* utf8_text, float font_size,
                            int bold, int monospace, float max_width,
                            float* out_width, float* out_height) {
        if (out_width) *out_width = 0.0f;
        if (out_height) *out_height = 0.0f;
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b || !b->gpu || !b->gpu->dwrite_factory() || !utf8_text || !utf8_text[0]) return;

        FontStyleKey fs = monospace ? (bold ? FontStyleKey::MonoBold : FontStyleKey::MonoRegular)
                                    : (bold ? FontStyleKey::Bold : FontStyleKey::Regular);
        bool wrap = max_width > 0.0f;
        IDWriteTextFormat* fmt = b->gpu->text_format(std::max(1.0f, font_size), fs,
                                                     DWRITE_TEXT_ALIGNMENT_LEADING,
                                                     DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                                                     wrap);
        if (!fmt) return;

        std::wstring w = utf8_to_wide(utf8_text);
        ComPtr<IDWriteTextLayout> layout;
        float lim_w = wrap ? max_width : 100000.0f;
        if (FAILED(b->gpu->dwrite_factory()->CreateTextLayout(
                w.c_str(), static_cast<UINT32>(w.size()), fmt, lim_w, 100000.0f, &layout))) {
            return;
        }
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) {
            if (out_width) *out_width = m.widthIncludingTrailingWhitespace;
            if (out_height) *out_height = m.height;
        }
    }

    static void draw_txt_ex(void* ctx, const char* utf8_text,
                            float x, float y, float w, float h,
                            float font_size, int bold, int monospace,
                            int align_h, int align_v,
                            int max_lines, uint32_t flags, uint32_t argb) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b || !b->dc || !b->gpu || !b->gpu->dwrite_factory() || !utf8_text || !utf8_text[0]) return;
        if (w <= 0.0f || h <= 0.0f) return;

        ColorF col = ColorF::from_argb(argb);
        if (col.a <= 0.001f) return;

        bool wrap = (flags & 1u) != 0;
        bool ellipsis = (flags & 2u) != 0;
        bool tabular = (flags & 4u) != 0;

        FontStyleKey fs = monospace ? (bold ? FontStyleKey::MonoBold : FontStyleKey::MonoRegular)
                                    : (bold ? FontStyleKey::Bold : FontStyleKey::Regular);
        DWRITE_TEXT_ALIGNMENT ha = DWRITE_TEXT_ALIGNMENT_LEADING;
        if (align_h == 1) ha = DWRITE_TEXT_ALIGNMENT_CENTER;
        else if (align_h == 2) ha = DWRITE_TEXT_ALIGNMENT_TRAILING;

        DWRITE_PARAGRAPH_ALIGNMENT va = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
        if (align_v == 1) va = DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
        else if (align_v == 2) va = DWRITE_PARAGRAPH_ALIGNMENT_FAR;

        IDWriteTextFormat* fmt = b->gpu->text_format(std::max(1.0f, font_size), fs, ha, va, wrap);
        if (!fmt) return;

        std::wstring wide = utf8_to_wide(utf8_text);
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(b->gpu->dwrite_factory()->CreateTextLayout(
                wide.c_str(), static_cast<UINT32>(wide.size()), fmt, w, h, &layout))) {
            return;
        }

        layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);

        if (tabular) {
            ComPtr<IDWriteTypography> typo;
            if (SUCCEEDED(b->gpu->dwrite_factory()->CreateTypography(&typo)) && typo) {
                DWRITE_FONT_FEATURE feat{ DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1 };
                typo->AddFontFeature(feat);
                DWRITE_TEXT_RANGE range{ 0, static_cast<UINT32>(wide.size()) };
                layout->SetTypography(typo.Get(), range);
            }
        }

        if (max_lines > 0) {
            UINT32 actual_lines = 0;
            layout->GetLineMetrics(nullptr, 0, &actual_lines);
            if (actual_lines > static_cast<UINT32>(max_lines)) {
                std::vector<DWRITE_LINE_METRICS> lm(actual_lines);
                if (SUCCEEDED(layout->GetLineMetrics(lm.data(), actual_lines, &actual_lines))) {
                    float sum_h = 0.0f;
                    UINT32 keep = std::min<UINT32>(actual_lines, static_cast<UINT32>(max_lines));
                    for (UINT32 i = 0; i < keep; ++i) sum_h += lm[i].height;
                    if (sum_h > 0.0f) {
                        layout->SetMaxHeight(std::min(h, sum_h));
                    }
                    // If ellipsis is requested and lines overflowed max_lines, truncate text cleanly at last visible line end
                    if (ellipsis && keep > 0) {
                        UINT32 keep_chars = 0;
                        for (UINT32 i = 0; i < keep; ++i) keep_chars += lm[i].length;
                        if (keep_chars > 0 && keep_chars < wide.size()) {
                            // Trim trailing newline/space and append ellipsis so multi-line overflow always shows "…"
                            UINT32 cut = keep_chars;
                            while (cut > 0 && (wide[cut - 1] == L'\n' || wide[cut - 1] == L'\r' || wide[cut - 1] == L' ')) {
                                --cut;
                            }
                            if (cut > 1) {
                                std::wstring trunc = wide.substr(0, cut - 1) + L"\u2026";
                                ComPtr<IDWriteTextLayout> trunc_layout;
                                if (SUCCEEDED(b->gpu->dwrite_factory()->CreateTextLayout(
                                        trunc.c_str(), static_cast<UINT32>(trunc.size()), fmt, w, std::min(h, sum_h), &trunc_layout))) {
                                    trunc_layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
                                    if (tabular) {
                                        ComPtr<IDWriteTypography> typo;
                                        if (SUCCEEDED(b->gpu->dwrite_factory()->CreateTypography(&typo)) && typo) {
                                            DWRITE_FONT_FEATURE feat{ DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1 };
                                            typo->AddFontFeature(feat);
                                            trunc_layout->SetTypography(typo.Get(), { 0, static_cast<UINT32>(trunc.size()) });
                                        }
                                    }
                                    layout = std::move(trunc_layout);
                                }
                            }
                        }
                    }
                }
            }
        }

        if (ellipsis) {
            DWRITE_TRIMMING trimming{};
            trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            ComPtr<IDWriteInlineObject> sign;
            if (SUCCEEDED(b->gpu->dwrite_factory()->CreateEllipsisTrimmingSign(fmt, &sign))) {
                layout->SetTrimming(&trimming, sign.Get());
            }
        } else {
            DWRITE_TRIMMING trimming{};
            trimming.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;
            layout->SetTrimming(&trimming, nullptr);
        }

        ComPtr<ID2D1SolidColorBrush> br;
        if (FAILED(b->dc->CreateSolidColorBrush(col.d2d(), &br))) return;

        float x0 = b->origin_x + x;
        float y0 = b->origin_y + y;
        b->dc->PushAxisAlignedClip(D2D1::RectF(x0, y0, x0 + w, y0 + h), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        b->dc->DrawTextLayout(D2D1::Point2F(x0, y0), layout.Get(), br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        b->dc->PopAxisAlignedClip();
    }

    static void set_cursor_fn(void* ctx, OvergridCursorKind cursor) {
        auto* b = static_cast<PluginDrawBridge*>(ctx);
        if (!b) return;
        b->requested_cursor = cursor;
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

        // v4 extensions
        api.draw_api_version = OVERGRID_PLUGIN_ABI_VERSION_V4;
        api.push_clip_rounded_rect = &push_clip_rr;
        api.pop_clip = &pop_clip_fn;
        api.draw_bgra_image_rect = &draw_img_rect;
        api.measure_text = &measure_txt;
        api.draw_text_ex = &draw_txt_ex;
        api.set_cursor = &set_cursor_fn;
        return api;
    }
};

} // namespace overgrid
