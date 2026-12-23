#pragma once

#include "core/types.hpp"
#include <map>
#include <string>
#include <vector>

namespace overgrid {

/// Tokenized Milanote Charcoal + Caelestia Shell palette with instant plugin layer overrides.
class ThemePalette {
public:
    ThemePalette();

    ColorF backdrop;
    ColorF dot_pattern;
    ColorF surface_base;
    ColorF surface_card;
    ColorF surface_header;
    ColorF surface_elevated;
    ColorF border_subtle;
    ColorF border_accent;
    ColorF accent_primary;
    ColorF accent_hover;
    ColorF accent_pressed;
    ColorF accent_soft;
    ColorF accent_glow;
    ColorF text_primary;
    ColorF text_secondary;
    ColorF text_muted;
    ColorF danger_base;
    ColorF danger_hover;
    ColorF warning;
    ColorF success;
    ColorF input_bg;
    ColorF control_idle;
    ColorF control_hover;
    ColorF control_pressed;

    uint64_t generation() const { return generation_; }

    ColorF get_token(std::string_view token_name) const;

    void set_plugin_layer(const std::string& plugin_id, int priority, int plugin_order,
                          const std::map<std::string, std::string>& tokens);
    void push_plugin_token(const std::string& plugin_id, int priority, int plugin_order,
                           const std::string& token_name, const std::string& hex);
    void remove_plugin(const std::string& plugin_id);
    void update_plugin_orders(const std::map<std::string, int>& order_map);
    void clear_all_plugins();

private:
    struct Layer {
        std::string plugin_id;
        int priority = 100;
        int plugin_order = 0;
        std::map<std::string, std::string> tokens;
    };

    void reset_defaults();
    void rebuild();
    void apply_token(std::string_view key, const ColorF& color);

    std::vector<Layer> layers_;
    std::map<std::string, ColorF> resolved_map_;
    uint64_t generation_ = 1;
};

} // namespace overgrid
