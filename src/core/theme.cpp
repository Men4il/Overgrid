#include "core/theme.hpp"
#include <algorithm>

namespace overgrid {

ThemePalette::ThemePalette() {
    reset_defaults();
    rebuild();
}

void ThemePalette::reset_defaults() {
    // Exact Milanote Charcoal palette from Overgrid v2.5 DarkPurpleTheme.xaml
    ColorF::parse_hex("#A8111111", backdrop);
    ColorF::parse_hex("#66FFFFFF", dot_pattern);
    ColorF::parse_hex("#F71D1D1D", surface_base);
    ColorF::parse_hex("#EB232323", surface_card);
    ColorF::parse_hex("#F5292929", surface_header);
    ColorF::parse_hex("#FA2E2E2E", surface_elevated);
    ColorF::parse_hex("#33FFFFFF", border_subtle);
    ColorF::parse_hex("#59FFFFFF", border_accent);
    ColorF::parse_hex("#FF3F3F46", accent_primary);
    ColorF::parse_hex("#FF52525B", accent_hover);
    ColorF::parse_hex("#FF323238", accent_pressed);
    ColorF::parse_hex("#38E4E4E7", accent_soft);
    ColorF::parse_hex("#FFE4E4E7", accent_glow);
    ColorF::parse_hex("#FFF0F0F0", text_primary);
    ColorF::parse_hex("#FF9A9A9A", text_secondary);
    ColorF::parse_hex("#FF666666", text_muted);
    ColorF::parse_hex("#FFDC2626", danger_base);
    ColorF::parse_hex("#FFEF4444", danger_hover);
    ColorF::parse_hex("#FFFBBF24", warning);
    ColorF::parse_hex("#FF4ADE80", success);
    ColorF::parse_hex("#FF1D1D1D", input_bg);
    ColorF::parse_hex("#FF2A2A2A", control_idle);
    ColorF::parse_hex("#FF3A3A3A", control_hover);
    ColorF::parse_hex("#FF484848", control_pressed);

    resolved_map_.clear();
    resolved_map_["Overlay.Backdrop.Brush"] = backdrop;
    resolved_map_["Overlay.DotPattern.Brush"] = dot_pattern;
    resolved_map_["Overlay.Surface.Base"] = surface_base;
    resolved_map_["Overlay.Surface.Card"] = surface_card;
    resolved_map_["Overlay.Surface.Header"] = surface_header;
    resolved_map_["Overlay.Surface.Elevated"] = surface_elevated;
    resolved_map_["Overlay.Border.Subtle"] = border_subtle;
    resolved_map_["Overlay.Border.Accent"] = border_accent;
    resolved_map_["Overlay.Accent.Primary"] = accent_primary;
    resolved_map_["Overlay.Accent.Hover"] = accent_hover;
    resolved_map_["Overlay.Accent.Pressed"] = accent_pressed;
    resolved_map_["Overlay.Accent.Soft"] = accent_soft;
    resolved_map_["Overlay.Accent.Glow"] = accent_glow;
    resolved_map_["Overlay.Text.Primary"] = text_primary;
    resolved_map_["Overlay.Text.Secondary"] = text_secondary;
    resolved_map_["Overlay.Text.Muted"] = text_muted;
    resolved_map_["Overlay.Danger.Base"] = danger_base;
    resolved_map_["Overlay.Danger.Hover"] = danger_hover;
    resolved_map_["Overlay.Warning.Brush"] = warning;
    resolved_map_["Overlay.Success.Brush"] = success;
    resolved_map_["Overlay.Input.Background"] = input_bg;
    resolved_map_["Overlay.Control.Idle"] = control_idle;
    resolved_map_["Overlay.Control.Hover"] = control_hover;
    resolved_map_["Overlay.Control.Pressed"] = control_pressed;
}

void ThemePalette::apply_token(std::string_view key, const ColorF& c) {
    resolved_map_[std::string(key)] = c;
    auto k = to_lower_ascii(key);
    auto strip_suffix = [](std::string s) {
        if (s.ends_with(".color")) s.resize(s.size() - 6);
        else if (s.ends_with(".brush")) s.resize(s.size() - 6);
        return s;
    };
    k = strip_suffix(k);

    if (k == "overlay.backdrop") backdrop = c;
    else if (k == "overlay.dotpattern") dot_pattern = c;
    else if (k == "overlay.surface.base") surface_base = c;
    else if (k == "overlay.surface.card") surface_card = c;
    else if (k == "overlay.surface.header") surface_header = c;
    else if (k == "overlay.surface.elevated") surface_elevated = c;
    else if (k == "overlay.border.subtle") border_subtle = c;
    else if (k == "overlay.border.accent") border_accent = c;
    else if (k == "overlay.accent.primary") accent_primary = c;
    else if (k == "overlay.accent.hover") accent_hover = c;
    else if (k == "overlay.accent.pressed") accent_pressed = c;
    else if (k == "overlay.accent.soft") accent_soft = c;
    else if (k == "overlay.accent.glow") accent_glow = c;
    else if (k == "overlay.text.primary") text_primary = c;
    else if (k == "overlay.text.secondary") text_secondary = c;
    else if (k == "overlay.text.muted") text_muted = c;
    else if (k == "overlay.danger.base") danger_base = c;
    else if (k == "overlay.danger.hover") danger_hover = c;
    else if (k == "overlay.warning") warning = c;
    else if (k == "overlay.success") success = c;
    else if (k == "overlay.input.background") input_bg = c;
    else if (k == "overlay.control.idle") control_idle = c;
    else if (k == "overlay.control.hover") control_hover = c;
    else if (k == "overlay.control.pressed") control_pressed = c;
}

ColorF ThemePalette::get_token(std::string_view token_name) const {
    auto it = resolved_map_.find(std::string(token_name));
    if (it != resolved_map_.end()) return it->second;
    return text_primary;
}

void ThemePalette::set_plugin_layer(const std::string& plugin_id, int priority, int plugin_order,
                                    const std::map<std::string, std::string>& tokens) {
    remove_plugin(plugin_id);
    layers_.push_back({ plugin_id, priority, plugin_order, tokens });
    rebuild();
}

void ThemePalette::push_plugin_token(const std::string& plugin_id, int priority, int plugin_order,
                                     const std::string& token_name, const std::string& hex) {
    for (auto& l : layers_) {
        if (l.plugin_id == plugin_id && l.priority == priority) {
            l.tokens[token_name] = hex;
            rebuild();
            return;
        }
    }
    Layer l;
    l.plugin_id = plugin_id;
    l.priority = priority;
    l.plugin_order = plugin_order;
    l.tokens[token_name] = hex;
    layers_.push_back(std::move(l));
    rebuild();
}

void ThemePalette::remove_plugin(const std::string& plugin_id) {
    auto n = std::erase_if(layers_, [&](const Layer& l) { return l.plugin_id == plugin_id; });
    if (n > 0) rebuild();
}

void ThemePalette::update_plugin_orders(const std::map<std::string, int>& order_map) {
    for (auto& l : layers_) {
        if (auto it = order_map.find(l.plugin_id); it != order_map.end())
            l.plugin_order = it->second;
    }
    rebuild();
}

void ThemePalette::clear_all_plugins() {
    if (!layers_.empty()) {
        layers_.clear();
        rebuild();
    }
}

void ThemePalette::rebuild() {
    reset_defaults();
    std::stable_sort(layers_.begin(), layers_.end(), [](const Layer& a, const Layer& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.plugin_order < b.plugin_order;
    });
    for (const auto& l : layers_) {
        for (const auto& [k, hex] : l.tokens) {
            ColorF c;
            if (ColorF::parse_hex(hex, c)) apply_token(k, c);
        }
    }
    ++generation_;
}

} // namespace overgrid
