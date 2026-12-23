#pragma once

#include "core/models.hpp"
#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "dock/window_enumerator.hpp"
#include "plugins/plugin_manager.hpp"
#include "render/dcomp_window.hpp"
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace overgrid {

/// Auto-closing hover bubble for per-tile settings (visibility, opacity, anchoring, size, spans, actions).
class TileBubblePopup final : public DCompWindow {
public:
    struct Callbacks {
        std::function<void()> on_changed;
        std::function<void()> on_anchor_changed;
        std::function<void()> on_size_changed;
        std::function<void()> on_snap_to_grid;
        std::function<void()> on_focus_window;
        std::function<void()> on_rebind_window;
        std::function<void()> on_spans_changed;
        std::function<void()> on_closed;
        std::function<OvergridTileSnapshot()> get_snapshot;
    };

    TileBubblePopup(GpuContext& gpu, const ThemePalette& theme, const PluginManager& plugins);

    bool create(HINSTANCE hinst);
    void open_for_tile(BoardConfig& board, TileItem& tile, float cur_w, float cur_h,
                       int global_opacity, const MonitorInfo& mon, POINT anchor_px, Callbacks cb);
    void close_bubble(bool immediate = false);
    bool contains_screen_point(int sx, int sy) const;
    bool tick(double now_sec);
    bool is_animating() const { return anim_active_; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    struct ClickItem { RectF r; std::function<void()> fn; };

    const ThemePalette& theme_;
    const PluginManager& plugins_;
    BoardConfig* board_ = nullptr;
    TileItem* tile_ = nullptr;
    int global_opacity_ = 35;
    float cur_w_ = 420.0f;
    float cur_h_ = 300.0f;
    Callbacks cb_;

    PointF mouse_dip_{ -1000, -1000 };
    RectF opacity_slider_r_{};
    bool dragging_slider_ = false;
    bool mouse_entered_ = false;
    double opened_sec_ = 0.0;
    bool anim_active_ = false;
    bool closing_ = false;
    double anim_start_ = 0.0;
    float anim_from_ = 0.0f;
    float anim_to_ = 1.0f;
    float anim_t_ = 1.0f;
    std::vector<ClickItem> clicks_;

    static constexpr UINT_PTR kHoverCheckTimer = 4201;
};

/// Modal-style GPU popup to pick an open Windows application, built-in widget, or plugin widget.
class TilePickerPopup final : public DCompWindow {
public:
    struct Result {
        TileKind kind = TileKind::Window;
        std::optional<WindowInfo> window;
        std::string plugin_widget_type_id;
        std::string plugin_widget_name;
        double plugin_default_w = 300.0;
        double plugin_default_h = 200.0;
    };

    TilePickerPopup(GpuContext& gpu, const ThemePalette& theme, const PluginManager& plugins);
    ~TilePickerPopup() override;

    bool create(HINSTANCE hinst);
    void open(const MonitorInfo& mon, const std::unordered_set<HWND>& exclude_handles,
              bool windows_only, const std::string& initial_search,
              std::function<void(std::optional<Result>)> on_done);
    void close_picker(bool emit_cancel = true);
    bool contains_screen_point(int sx, int sy) const;
    bool tick(double now_sec);
    bool is_animating() const { return anim_active_; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    void refresh_windows();
    void apply_filter();
    void create_search_edit();

    const ThemePalette& theme_;
    const PluginManager& plugins_;
    HINSTANCE hinst_ = nullptr;
    HWND search_edit_ = nullptr;
    HFONT edit_font_ = nullptr;
    HBRUSH edit_bg_brush_ = nullptr;

    std::unordered_set<HWND> exclude_;
    bool windows_only_ = false;
    std::vector<WindowInfo> all_windows_;
    std::vector<WindowInfo> filtered_;
    int selected_idx_ = -1;
    int scroll_offset_ = 0;
    PointF mouse_dip_{ -1000, -1000 };
    bool anim_active_ = false;
    double anim_start_ = 0.0;
    float anim_t_ = 1.0f;
    bool opening_ = false;
    std::function<void(std::optional<Result>)> on_done_;

    struct ClickItem { RectF r; std::function<void()> fn; };
    std::vector<ClickItem> clicks_;
    std::vector<std::pair<RectF, int>> row_rects_;
};

/// GPU Plugin Manager dialog: list, toggle, priority ↑/↓, install .goplugin/.zip (file dialog + Drag&Drop), reset.
class PluginManagerPopup final : public DCompWindow {
public:
    PluginManagerPopup(GpuContext& gpu, const ThemePalette& theme, PluginManager& plugins);

    bool create(HINSTANCE hinst);
    void open(const MonitorInfo& mon, std::function<void(const std::string&, const std::string&)> notify,
              std::function<void()> on_closed);
    void close_dialog();
    bool tick(double now_sec);
    bool is_animating() const { return anim_active_; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    void browse_and_install();

    const ThemePalette& theme_;
    PluginManager& plugins_;
    std::function<void(const std::string&, const std::string&)> notify_;
    std::function<void()> on_closed_;
    PointF mouse_dip_{ -1000, -1000 };
    int scroll_ = 0;
    bool anim_active_ = false;
    double anim_start_ = 0.0;
    float anim_t_ = 1.0f;

    struct ClickItem { RectF r; std::function<void()> fn; };
    std::vector<ClickItem> clicks_;
};

/// Compact GPU input dialog for creating or renaming a board.
class BoardNamePopup final : public DCompWindow {
public:
    BoardNamePopup(GpuContext& gpu, const ThemePalette& theme);
    ~BoardNamePopup() override;

    bool create(HINSTANCE hinst);
    void open(const MonitorInfo& mon, const std::string& title, const std::string& initial_value,
              std::function<void(std::optional<std::string>)> on_done);
    void close_dialog(bool emit_cancel = true);
    bool tick(double now_sec);
    bool is_animating() const { return anim_active_; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    void confirm();
    bool has_selection() const { return caret_ != sel_anchor_; }
    void delete_selection();
    void copy_to_clipboard() const;
    void paste_from_clipboard();
    ComPtr<IDWriteTextLayout> build_text_layout() const;
    size_t hit_test_text_pos(float dip_x) const;
    void ensure_caret_visible(IDWriteTextLayout* layout, float view_w);
    void reset_caret_blink();

    static constexpr UINT_PTR kCaretTimerId = 4301;
    static constexpr size_t kMaxNameLength = 64;

    const ThemePalette& theme_;
    std::string title_;
    std::wstring text_;
    size_t caret_ = 0;
    size_t sel_anchor_ = 0;
    float scroll_x_ = 0.0f;
    bool focused_ = false;
    bool dragging_text_ = false;
    double caret_blink_start_ = 0.0;
    PointF mouse_dip_{ -1000, -1000 };
    bool anim_active_ = false;
    double anim_start_ = 0.0;
    float anim_t_ = 1.0f;
    RectF input_rect_{};
    RectF btn_ok_{};
    RectF btn_cancel_{};
    std::function<void(std::optional<std::string>)> on_done_;
};

} // namespace overgrid
