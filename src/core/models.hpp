#pragma once

#include "core/types.hpp"
#include "overgrid_plugin_sdk.h"
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace overgrid {

enum class TileKind {
    Window = 0,
    MediaWidget = 1,
    NotesWidget = 2,
    TimerWidget = 3,
    PluginWidget = 4
};

enum class DockEdge {
    Top = 0,
    Bottom = 1,
    Left = 2,
    Right = 3
};

enum class NotificationDisplayMode {
    Always = 0,
    OverlayOnly = 1
};

enum class TileControlsDisplayMode {
    AltHovered = 0,
    AltAll = 1,
    Always = 2
};

struct TileItem {
    std::string id = generate_guid_hex();
    int row = 0;
    int col = 0;
    int row_span = 1;
    int col_span = 1;
    TileKind kind = TileKind::Window;
    std::string title;

    std::optional<double> custom_width;
    std::optional<double> custom_height;

    bool is_free_positioned = false;
    double free_x = 0.0;
    double free_y = 0.0;

    std::optional<bool> anchor_override;
    bool visible_when_hidden = true;
    std::optional<int> hidden_opacity_override;

    std::string notes_text;
    int timer_preset_seconds = 300;

    std::string plugin_widget_type_id;
    std::map<std::string, std::string> plugin_widget_state;
    std::map<std::string, std::string> plugin_state; // plugin_id -> JSON string (SDK v4)

    std::string last_process_name;
    std::string last_window_title_hint;

    // Runtime-only state
    HWND window_handle = nullptr;
    int z_index = 10;

    int effective_hidden_opacity(int global_hidden_opacity) const {
        if (!visible_when_hidden) return 0;
        return std::clamp(hidden_opacity_override.value_or(global_hidden_opacity), 0, 100);
    }

    bool occupies(int r, int c) const {
        return r >= row && r < row + row_span && c >= col && c < col + col_span;
    }

    bool overlaps(int r, int c, int rspan, int cspan) const {
        return row < r + rspan && row + row_span > r && col < c + cspan && col + col_span > c;
    }

    TileItem clone_for_duplicate() const;
};

struct BoardConfig {
    static constexpr int MinGridSize = 1;
    static constexpr int MaxGridSize = 10;

    std::string id = generate_guid_hex();
    std::string name = "Основная";

    bool is_board_mode = false;
    int grid_columns = 6;
    int grid_rows = 2;
    bool anchor_to_screen_by_default = false;

    std::vector<double> column_weights = { 1, 1, 1, 1, 1, 1 };
    std::vector<double> row_weights = { 1, 1 };
    std::vector<TileItem> tiles;

    bool is_tile_anchored(const TileItem& t) const {
        return t.anchor_override.value_or(anchor_to_screen_by_default);
    }

    void resize_grid(int new_cols, int new_rows, const std::function<void(const TileItem&)>& on_removed = nullptr);
    void ensure_valid();
    BoardConfig clone_as_new(const std::string& new_name) const;
    TileItem* find_tile(const std::string& tile_id);
    const TileItem* find_tile(const std::string& tile_id) const;
};

struct PluginSettingsConfig {
    std::vector<std::string> enabled_ids;
    std::vector<std::string> priority_order;
    bool auto_update_plugins = true;
    std::vector<std::string> registry_urls;
};

struct OverlayConfig {
    static constexpr int CurrentSchemaVersion = 2;

    int schema_version = CurrentSchemaVersion;
    std::string active_board_id;

    // Default hotkey: Ctrl + Shift + Space
    uint32_t hotkey_modifiers = MOD_CONTROL | MOD_SHIFT;
    uint32_t hotkey_vk = VK_SPACE;
    std::string hotkey_display = "Ctrl + Shift + Space";

    // Default capture window hotkey: Ctrl + Shift + G
    uint32_t capture_hotkey_modifiers = MOD_CONTROL | MOD_SHIFT;
    uint32_t capture_hotkey_vk = 0x47;
    std::string capture_hotkey_display = "Ctrl + Shift + G";

    // Default tile drag hold hotkey: Space (+ LMB)
    uint32_t drag_hotkey_vk = VK_SPACE;
    std::string drag_hotkey_display = "Space";

    // Default tile controls hold hotkey: Alt
    uint32_t controls_hotkey_vk = VK_MENU;
    std::string controls_hotkey_display = "Alt";

    int hidden_opacity = 35;
    int open_backdrop_opacity = 75;
    int monitor_index = 0;

    DockEdge dock_bar_edge = DockEdge::Top;
    bool dock_bar_auto_hide = false;
    NotificationDisplayMode notification_mode = NotificationDisplayMode::Always;
    bool show_backdrop_dots = true;
    bool sync_window_during_drag = true;
    bool auto_update = true;
    TileControlsDisplayMode tile_controls_mode = TileControlsDisplayMode::AltHovered;

    PluginSettingsConfig plugins;
    std::vector<BoardConfig> boards;

    BoardConfig& active_board();
    const BoardConfig& active_board() const;
    void ensure_valid();
};

// Grid layout calculations (pure geometry, zero WPF overhead)
struct GridGeometry {
    std::vector<float> col_x;
    std::vector<float> col_w;
    std::vector<float> row_y;
    std::vector<float> row_h;
    float splitter_gap = 8.0f;

    RectF cell_rect(int row, int col, int row_span = 1, int col_span = 1) const;
    RectF v_splitter_rect(int col_idx, float total_top, float total_h) const;
    RectF h_splitter_rect(int row_idx, float total_left, float total_w) const;
};

namespace grid_layout {

bool is_cell_occupied(const std::vector<TileItem>& tiles, int row, int col, const std::string& exclude_tile_id = "");
bool can_place(const BoardConfig& board, int row, int col, int row_span, int col_span, const std::string& exclude_tile_id = "");
std::optional<std::pair<int, int>> find_first_free_cell(const BoardConfig& board);

bool can_expand_right(const BoardConfig& board, const TileItem& t);
bool can_expand_left(const BoardConfig& board, const TileItem& t);
bool can_expand_down(const BoardConfig& board, const TileItem& t);
bool can_expand_up(const BoardConfig& board, const TileItem& t);
bool can_shrink_width(const TileItem& t);
bool can_shrink_height(const TileItem& t);

GridGeometry compute_grid_geometry(const BoardConfig& board, RectF workspace_rect);
RectF compute_tile_rect(const BoardConfig& board, const GridGeometry& geom, const TileItem& tile, RectF workspace_rect);

const char* tile_kind_to_string(TileKind k);
TileKind tile_kind_from_string_or_int(const std::string& s, int num_fallback = 0);
const char* dock_edge_to_string(DockEdge e);
DockEdge dock_edge_from_string(const std::string& s);

} // namespace grid_layout

} // namespace overgrid
