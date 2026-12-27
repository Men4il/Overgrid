#include "core/models.hpp"
#include "core/version.hpp"
#include <algorithm>
#include <cmath>

namespace overgrid {

TileItem TileItem::clone_for_duplicate() const {
    TileItem copy = *this;
    copy.id = generate_guid_hex();
    copy.window_handle = nullptr;
    return copy;
}

void BoardConfig::resize_grid(int new_cols, int new_rows, const std::function<void(const TileItem&)>& on_removed) {
    new_cols = std::clamp(new_cols, MinGridSize, MaxGridSize);
    new_rows = std::clamp(new_rows, MinGridSize, MaxGridSize);

    auto old_cw = column_weights;
    auto old_rw = row_weights;

    grid_columns = new_cols;
    grid_rows = new_rows;

    column_weights.assign(static_cast<size_t>(new_cols), 1.0);
    for (int c = 0; c < new_cols; ++c) {
        if (static_cast<size_t>(c) < old_cw.size() && old_cw[c] >= 0.15)
            column_weights[c] = old_cw[c];
    }

    row_weights.assign(static_cast<size_t>(new_rows), 1.0);
    for (int r = 0; r < new_rows; ++r) {
        if (static_cast<size_t>(r) < old_rw.size() && old_rw[r] >= 0.15)
            row_weights[r] = old_rw[r];
    }

    std::vector<TileItem> kept;
    kept.reserve(tiles.size());
    for (auto& t : tiles) {
        if (t.is_free_positioned) {
            kept.push_back(std::move(t));
            continue;
        }
        if (t.col >= new_cols || t.row >= new_rows) {
            if (on_removed) on_removed(t);
        } else {
            if (t.col + t.col_span > new_cols) t.col_span = std::max(1, new_cols - t.col);
            if (t.row + t.row_span > new_rows) t.row_span = std::max(1, new_rows - t.row);
            kept.push_back(std::move(t));
        }
    }
    tiles = std::move(kept);
}

void BoardConfig::ensure_valid() {
    if (id.empty()) id = generate_guid_hex();
    if (name.empty()) name = "Доска";

    grid_columns = std::clamp(grid_columns, MinGridSize, MaxGridSize);
    grid_rows = std::clamp(grid_rows, MinGridSize, MaxGridSize);

    std::vector<double> next_cw(static_cast<size_t>(grid_columns), 1.0);
    for (int i = 0; i < grid_columns; ++i) {
        if (static_cast<size_t>(i) < column_weights.size() && !std::isnan(column_weights[i]) && column_weights[i] >= 0.15)
            next_cw[i] = column_weights[i];
    }
    column_weights = std::move(next_cw);

    std::vector<double> next_rw(static_cast<size_t>(grid_rows), 1.0);
    for (int i = 0; i < grid_rows; ++i) {
        if (static_cast<size_t>(i) < row_weights.size() && !std::isnan(row_weights[i]) && row_weights[i] >= 0.15)
            next_rw[i] = row_weights[i];
    }
    row_weights = std::move(next_rw);

    std::erase_if(tiles, [this](const TileItem& t) {
        if (t.is_free_positioned) return false;
        return t.row < 0 || t.col < 0 ||
               t.row + t.row_span > grid_rows ||
               t.col + t.col_span > grid_columns ||
               t.row_span < 1 || t.col_span < 1;
    });
}

BoardConfig BoardConfig::clone_as_new(const std::string& new_name) const {
    BoardConfig copy;
    copy.id = generate_guid_hex();
    copy.name = new_name;
    copy.is_board_mode = is_board_mode;
    copy.grid_columns = grid_columns;
    copy.grid_rows = grid_rows;
    copy.anchor_to_screen_by_default = anchor_to_screen_by_default;
    copy.column_weights = column_weights;
    copy.row_weights = row_weights;
    for (const auto& t : tiles) copy.tiles.push_back(t.clone_for_duplicate());
    copy.ensure_valid();
    return copy;
}

TileItem* BoardConfig::find_tile(const std::string& tile_id) {
    for (auto& t : tiles) {
        if (t.id == tile_id) return &t;
    }
    return nullptr;
}

const TileItem* BoardConfig::find_tile(const std::string& tile_id) const {
    for (const auto& t : tiles) {
        if (t.id == tile_id) return &t;
    }
    return nullptr;
}

BoardConfig& OverlayConfig::active_board() {
    if (boards.empty()) ensure_valid();
    for (auto& b : boards) {
        if (b.id == active_board_id) return b;
    }
    return boards.front();
}

const BoardConfig& OverlayConfig::active_board() const {
    for (const auto& b : boards) {
        if (b.id == active_board_id) return b;
    }
    return boards.front();
}

void OverlayConfig::ensure_valid() {
    schema_version = CurrentSchemaVersion;
    hidden_opacity = std::clamp(hidden_opacity, 0, 100);
    open_backdrop_opacity = std::clamp(open_backdrop_opacity, 0, 100);
    if (hotkey_vk == 0) {
        hotkey_modifiers = 0;
        hotkey_display.clear();
    }
    if (capture_hotkey_vk == 0) {
        capture_hotkey_modifiers = 0;
        capture_hotkey_display.clear();
    }
    if (drag_hotkey_vk == 0) {
        drag_hotkey_display.clear();
    }
    if (controls_hotkey_vk == 0) {
        controls_hotkey_display.clear();
    }
    for (auto& u : plugins.registry_urls) {
        if (u == kFallbackPluginRegistryUrl) {
            u = kDefaultPluginRegistryUrl;
        }
    }
    {
        std::vector<std::string> dedup;
        for (const auto& u : plugins.registry_urls) {
            if (!u.empty() && std::find(dedup.begin(), dedup.end(), u) == dedup.end()) {
                dedup.push_back(u);
            }
        }
        plugins.registry_urls = std::move(dedup);
    }
    if (plugins.registry_urls.empty()) {
        plugins.registry_urls.push_back(kDefaultPluginRegistryUrl);
    }
    if (boards.empty()) {
        BoardConfig b;
        b.name = "Основная";
        b.ensure_valid();
        boards.push_back(std::move(b));
    }
    for (auto& b : boards) b.ensure_valid();

    bool found = false;
    for (const auto& b : boards) {
        if (b.id == active_board_id) { found = true; break; }
    }
    if (!found) active_board_id = boards.front().id;
}

RectF GridGeometry::cell_rect(int row, int col, int row_span, int col_span) const {
    if (col < 0 || row < 0 ||
        static_cast<size_t>(col) >= col_x.size() ||
        static_cast<size_t>(row) >= row_y.size()) {
        return {};
    }
    int end_col = std::min<int>(col + std::max(1, col_span) - 1, static_cast<int>(col_x.size()) - 1);
    int end_row = std::min<int>(row + std::max(1, row_span) - 1, static_cast<int>(row_y.size()) - 1);
    float x0 = col_x[col];
    float y0 = row_y[row];
    float x1 = col_x[end_col] + col_w[end_col];
    float y1 = row_y[end_row] + row_h[end_row];
    return { x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0) };
}

RectF GridGeometry::v_splitter_rect(int col_idx, float total_top, float total_h) const {
    if (col_idx < 0 || static_cast<size_t>(col_idx + 1) >= col_x.size()) return {};
    float x = col_x[col_idx] + col_w[col_idx];
    return { x, total_top, splitter_gap, total_h };
}

RectF GridGeometry::h_splitter_rect(int row_idx, float total_left, float total_w) const {
    if (row_idx < 0 || static_cast<size_t>(row_idx + 1) >= row_y.size()) return {};
    float y = row_y[row_idx] + row_h[row_idx];
    return { total_left, y, total_w, splitter_gap };
}

namespace grid_layout {

bool is_cell_occupied(const std::vector<TileItem>& tiles, int row, int col, const std::string& exclude_tile_id) {
    for (const auto& t : tiles) {
        if (t.is_free_positioned) continue;
        if (!exclude_tile_id.empty() && t.id == exclude_tile_id) continue;
        if (t.occupies(row, col)) return true;
    }
    return false;
}

bool can_place(const BoardConfig& board, int row, int col, int row_span, int col_span, const std::string& exclude_tile_id) {
    if (row < 0 || col < 0 || row_span < 1 || col_span < 1) return false;
    if (row + row_span > board.grid_rows || col + col_span > board.grid_columns) return false;
    for (const auto& t : board.tiles) {
        if (t.is_free_positioned) continue;
        if (!exclude_tile_id.empty() && t.id == exclude_tile_id) continue;
        if (t.overlaps(row, col, row_span, col_span)) return false;
    }
    return true;
}

std::optional<std::pair<int, int>> find_first_free_cell(const BoardConfig& board) {
    for (int r = 0; r < board.grid_rows; ++r) {
        for (int c = 0; c < board.grid_columns; ++c) {
            if (!is_cell_occupied(board.tiles, r, c)) return std::make_pair(r, c);
        }
    }
    return std::nullopt;
}

bool can_expand_right(const BoardConfig& board, const TileItem& t) {
    return !t.is_free_positioned && can_place(board, t.row, t.col, t.row_span, t.col_span + 1, t.id);
}

bool can_expand_left(const BoardConfig& board, const TileItem& t) {
    return !t.is_free_positioned && can_place(board, t.row, t.col - 1, t.row_span, t.col_span + 1, t.id);
}

bool can_expand_down(const BoardConfig& board, const TileItem& t) {
    return !t.is_free_positioned && can_place(board, t.row, t.col, t.row_span + 1, t.col_span, t.id);
}

bool can_expand_up(const BoardConfig& board, const TileItem& t) {
    return !t.is_free_positioned && can_place(board, t.row - 1, t.col, t.row_span + 1, t.col_span, t.id);
}

bool can_shrink_width(const TileItem& t) { return !t.is_free_positioned && t.col_span > 1; }
bool can_shrink_height(const TileItem& t) { return !t.is_free_positioned && t.row_span > 1; }

GridGeometry compute_grid_geometry(const BoardConfig& board, RectF ws) {
    GridGeometry g;
    int cols = std::max(1, board.grid_columns);
    int rows = std::max(1, board.grid_rows);
    g.splitter_gap = 8.0f;

    float avail_w = std::max(100.0f, ws.w - g.splitter_gap * static_cast<float>(cols - 1));
    float avail_h = std::max(100.0f, ws.h - g.splitter_gap * static_cast<float>(rows - 1));

    double total_cw = 0.0;
    for (int c = 0; c < cols; ++c) {
        total_cw += (static_cast<size_t>(c) < board.column_weights.size() ? board.column_weights[c] : 1.0);
    }
    if (total_cw <= 0.0) total_cw = cols;

    double total_rw = 0.0;
    for (int r = 0; r < rows; ++r) {
        total_rw += (static_cast<size_t>(r) < board.row_weights.size() ? board.row_weights[r] : 1.0);
    }
    if (total_rw <= 0.0) total_rw = rows;

    g.col_x.resize(cols);
    g.col_w.resize(cols);
    float cx = ws.x;
    for (int c = 0; c < cols; ++c) {
        double w = (static_cast<size_t>(c) < board.column_weights.size() ? board.column_weights[c] : 1.0);
        float px = static_cast<float>(avail_w * (w / total_cw));
        g.col_x[c] = cx;
        g.col_w[c] = px;
        cx += px + g.splitter_gap;
    }

    g.row_y.resize(rows);
    g.row_h.resize(rows);
    float cy = ws.y;
    for (int r = 0; r < rows; ++r) {
        double h = (static_cast<size_t>(r) < board.row_weights.size() ? board.row_weights[r] : 1.0);
        float py = static_cast<float>(avail_h * (h / total_rw));
        g.row_y[r] = cy;
        g.row_h[r] = py;
        cy += py + g.splitter_gap;
    }

    return g;
}

RectF compute_tile_rect(const BoardConfig& board, const GridGeometry& geom, const TileItem& tile, RectF ws) {
    if (tile.is_free_positioned) {
        float w = static_cast<float>(tile.custom_width.value_or(440.0));
        float h = static_cast<float>(tile.custom_height.value_or(310.0));
        return { ws.x + static_cast<float>(tile.free_x), ws.y + static_cast<float>(tile.free_y), w, h };
    }
    RectF r = geom.cell_rect(tile.row, tile.col, tile.row_span, tile.col_span);
    if (tile.custom_width.has_value()) r.w = static_cast<float>(*tile.custom_width);
    if (tile.custom_height.has_value()) r.h = static_cast<float>(*tile.custom_height);
    return r;
}

const char* tile_kind_to_string(TileKind k) {
    switch (k) {
        case TileKind::Window: return "Window";
        case TileKind::MediaWidget: return "MediaWidget";
        case TileKind::NotesWidget: return "NotesWidget";
        case TileKind::TimerWidget: return "TimerWidget";
        case TileKind::PluginWidget: return "PluginWidget";
    }
    return "Window";
}

TileKind tile_kind_from_string_or_int(const std::string& s, int num_fallback) {
    if (!s.empty()) {
        auto low = to_lower_ascii(s);
        if (low == "window") return TileKind::Window;
        if (low == "mediawidget") return TileKind::MediaWidget;
        if (low == "noteswidget") return TileKind::NotesWidget;
        if (low == "timerwidget") return TileKind::TimerWidget;
        if (low == "pluginwidget") return TileKind::PluginWidget;
    }
    switch (num_fallback) {
        case 1: return TileKind::MediaWidget;
        case 2: return TileKind::NotesWidget;
        case 3: return TileKind::TimerWidget;
        case 4: return TileKind::PluginWidget;
        default: return TileKind::Window;
    }
}

const char* dock_edge_to_string(DockEdge e) {
    switch (e) {
        case DockEdge::Top: return "Top";
        case DockEdge::Bottom: return "Bottom";
        case DockEdge::Left: return "Left";
        case DockEdge::Right: return "Right";
    }
    return "Top";
}

DockEdge dock_edge_from_string(const std::string& s) {
    auto low = to_lower_ascii(s);
    if (low == "bottom") return DockEdge::Bottom;
    if (low == "left") return DockEdge::Left;
    if (low == "right") return DockEdge::Right;
    return DockEdge::Top;
}

} // namespace grid_layout

} // namespace overgrid
