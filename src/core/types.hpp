#pragma once

#include <windows.h>
#include <d2d1_3.h>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <algorithm>
#include <chrono>

namespace overgrid {

struct PointF {
    float x = 0.0f;
    float y = 0.0f;
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool empty() const { return w <= 0.0f || h <= 0.0f; }

    bool contains(float px, float py) const {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }

    RectF inset(float dx, float dy) const {
        return { x + dx, y + dy, std::max(0.0f, w - 2.0f * dx), std::max(0.0f, h - 2.0f * dy) };
    }

    D2D1_RECT_F d2d() const { return D2D1::RectF(x, y, x + w, y + h); }
};

struct ColorF {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    D2D1_COLOR_F d2d() const { return D2D1::ColorF(r, g, b, a); }
    ColorF with_alpha(float alpha) const { return { r, g, b, std::clamp(alpha, 0.0f, 1.0f) }; }

    uint32_t to_argb() const {
        auto byte = [](float v) -> uint32_t {
            return static_cast<uint32_t>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
        };
        return (byte(a) << 24) | (byte(r) << 16) | (byte(g) << 8) | byte(b);
    }

    static ColorF from_argb(uint32_t argb) {
        return {
            ((argb >> 16) & 0xFF) / 255.0f,
            ((argb >> 8) & 0xFF) / 255.0f,
            (argb & 0xFF) / 255.0f,
            ((argb >> 24) & 0xFF) / 255.0f
        };
    }

    static bool parse_hex(std::string_view hex, ColorF& out) {
        while (!hex.empty() && (hex.front() == ' ' || hex.front() == '#')) hex.remove_prefix(1);
        while (!hex.empty() && hex.back() == ' ') hex.remove_suffix(1);
        auto hex_val = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };
        if (hex.size() != 6 && hex.size() != 8) return false;
        uint32_t val = 0;
        for (char c : hex) {
            int d = hex_val(c);
            if (d < 0) return false;
            val = (val << 4) | static_cast<uint32_t>(d);
        }
        if (hex.size() == 6) val |= 0xFF000000u;
        out = from_argb(val);
        return true;
    }
};

// Smooth easing curves matching Overgrid v2.5 UiMotion (Quintic / Quartic / Cubic)
inline float ease_out_quint(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv * inv * inv;
}

inline float ease_out_quart(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv * inv;
}

inline float ease_in_out_cubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
}

inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

/// Critically-damped analytical spring for C1-continuous interruptible animations
/// (smoothly reverses direction mid-flight with zero position or velocity snap).
struct SpringAnim {
    float value = 0.0f;
    float velocity = 0.0f;
    float target = 0.0f;
    float omega = 24.0f;
    double last_sec = 0.0;
    bool active = false;

    void snap(float v) {
        value = std::clamp(v, 0.0f, 1.0f);
        target = value;
        velocity = 0.0f;
        active = false;
        last_sec = 0.0;
    }

    void animate_to(float dst, float stiffness, double now_sec) {
        if (active && last_sec > 0.0 && now_sec > last_sec) {
            step_dt(static_cast<float>(std::clamp(now_sec - last_sec, 0.0, 0.05)));
        }
        target = std::clamp(dst, 0.0f, 1.0f);
        omega = std::max(1.0f, stiffness);
        last_sec = now_sec;
        if (std::fabs(value - target) < 0.0015f && std::fabs(velocity) < 0.02f) {
            value = target;
            velocity = 0.0f;
            active = false;
        } else {
            active = true;
        }
    }

    bool tick(double now_sec) {
        if (!active) return false;
        double raw_dt = (last_sec > 0.0) ? (now_sec - last_sec) : 0.016;
        last_sec = now_sec;
        float dt = static_cast<float>(std::clamp(raw_dt, 0.0005, 0.05));
        step_dt(dt);
        if (std::fabs(value - target) < 0.002f && std::fabs(velocity) < 0.02f) {
            value = target;
            velocity = 0.0f;
            active = false;
        }
        return active;
    }

private:
    void step_dt(float dt) {
        if (dt <= 0.0f) return;
        float x0 = value - target;
        float e = std::exp(-omega * dt);
        float c1 = x0;
        float c2 = velocity + omega * x0;
        value = target + (c1 + c2 * dt) * e;
        velocity = (c2 - omega * (c1 + c2 * dt)) * e;
        if (value < 0.0f) {
            value = 0.0f;
            if (velocity < 0.0f) velocity = 0.0f;
        } else if (value > 1.0f) {
            value = 1.0f;
            if (velocity > 0.0f) velocity = 0.0f;
        }
    }
};

inline double now_seconds() {
    using clock = std::chrono::steady_clock;
    static const auto start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}

// UTF-8 <-> UTF-16 helpers
inline std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

inline std::string wide_to_utf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::string to_lower_ascii(std::string_view s) {
    std::string r(s);
    for (char& c : r) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return r;
}

inline bool icontains_utf8(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto wh = utf8_to_wide(haystack);
    auto wn = utf8_to_wide(needle);
    CharLowerBuffW(wh.data(), static_cast<DWORD>(wh.size()));
    CharLowerBuffW(wn.data(), static_cast<DWORD>(wn.size()));
    return wh.find(wn) != std::wstring::npos;
}

inline std::string generate_guid_hex() {
    GUID g{};
    CoCreateGuid(&g);
    char buf[33];
    snprintf(buf, sizeof(buf),
        "%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x",
        g.Data1, g.Data2, g.Data3,
        g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
        g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return std::string(buf, 32);
}

} // namespace overgrid
