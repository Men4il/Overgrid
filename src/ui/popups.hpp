#pragma once

#include "core/models.hpp"
#include "core/monitor_cache.hpp"
#include "core/theme.hpp"
#include "dock/window_enumerator.hpp"
#include "plugins/plugin_manager.hpp"
#include "plugins/plugin_store.hpp"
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

    TileBubblePopup(GpuContext& gpu, const ThemePalette& theme, PluginManager& plugins);

    bool create(HINSTANCE hinst);
    void open_for_tile(BoardConfig& board, TileItem& tile, float cur_w, float cur_h,
                       int global_opacity, const MonitorInfo& mon, POINT anchor_px, Callbacks cb);
    void close_bubble(bool immediate = false);
    bool is_open() const { return is_visible() && !closing_; }
    bool is_open_for_tile(const std::string& tile_id) const { return is_visible() && !closing_ && tile_ && tile_->id == tile_id; }
    bool contains_screen_point(int sx, int sy) const;
    bool tick(double now_sec);
    bool is_animating() const { return anim_.active; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    struct ClickItem { RectF r; std::function<void()> fn; };

    const ThemePalette& theme_;
    PluginManager& plugins_;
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
    SpringAnim anim_;
    bool closing_ = false;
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
    void close_picker(bool emit_cancel = true, bool immediate = false);
    bool is_open() const { return is_visible() && !closing_; }
    bool contains_screen_point(int sx, int sy) const;
    bool tick(double now_sec);
    bool is_animating() const { return anim_.active; }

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
    SpringAnim anim_;
    bool closing_ = false;
    bool opening_ = false;
    std::function<void(std::optional<Result>)> on_done_;

    struct ClickItem { RectF r; std::function<void()> fn; };
    std::vector<ClickItem> clicks_;
    std::vector<std::pair<RectF, int>> row_rects_;
};

/// GPU Plugin Manager & Open-Network Plugin Browser dialog:
/// - Installed tab: list, toggle, priority ↑/↓, one-click update, uninstall, local .goplugin/Drag&Drop, auto-update toggle
/// - Catalog tab: federated open-network browser with ETag offline cache, search, categories, GitHub/URL install, custom registries
class PluginManagerPopup final : public DCompWindow {
public:
    enum class Tab {
        Installed = 0,
        Catalog = 1
    };

    struct Callbacks {
        std::function<void(const std::string& title, const std::string& msg)> notify;
        std::function<void()> on_closed;
        std::function<void(bool manual)> on_refresh_catalog;
        std::function<void(bool manual)> on_check_updates;
        std::function<void(bool enabled)> on_toggle_auto_update;
        std::function<void(const PluginCatalogEntry& entry)> on_install_entry;
        std::function<void()> on_prompt_install_source;
        std::function<void()> on_prompt_add_registry;
        std::function<void()> on_publish_plugin;
        std::function<void()> on_open_web_catalog;
    };

    PluginManagerPopup(GpuContext& gpu, const ThemePalette& theme, OverlayConfig& cfg,
                       PluginManager& plugins, PluginStore& store);

    bool create(HINSTANCE hinst);
    void open(const MonitorInfo& mon, Callbacks cb, Tab initial_tab = Tab::Installed,
              const std::string& initial_search = {});
    void set_tab(Tab tab);
    void close_dialog(bool immediate = false);
    bool is_open() const { return is_visible() && !closing_; }
    bool tick(double now_sec);
    bool is_animating() const { return anim_.active; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    void browse_and_install();
    void render_installed_tab(ID2D1DeviceContext* dc, float px, float py, float pw, float H);
    void render_catalog_tab(ID2D1DeviceContext* dc, float px, float py, float pw, float H);

    const ThemePalette& theme_;
    OverlayConfig& cfg_;
    PluginManager& plugins_;
    PluginStore& store_;
    Callbacks cb_;

    Tab active_tab_ = Tab::Installed;
    std::string active_category_; // empty = all
    std::string pending_consent_id_; // 2-step safety confirmation for community native DLLs
    std::wstring search_text_;
    bool search_focused_ = false;
    RectF search_rect_{};

    PointF mouse_dip_{ -1000, -1000 };
    int installed_scroll_ = 0;
    int catalog_scroll_ = 0;
    SpringAnim anim_;
    bool closing_ = false;

    struct ClickItem { RectF r; std::function<void()> fn; };
    std::vector<ClickItem> clicks_;
};

/// Compact GPU input dialog for creating/renaming a board or entering a plugin URL/repo.
class BoardNamePopup final : public DCompWindow {
public:
    BoardNamePopup(GpuContext& gpu, const ThemePalette& theme);
    ~BoardNamePopup() override;

    bool create(HINSTANCE hinst);
    void open(const MonitorInfo& mon, const std::string& title, const std::string& initial_value,
              std::function<void(std::optional<std::string>)> on_done,
              size_t max_len = 64, float width_dip = 360.0f);
    void close_dialog(bool emit_cancel = true, bool immediate = false);
    bool is_open() const { return is_visible() && !closing_; }
    const std::string& current_title() const { return title_; }
    bool tick(double now_sec);
    bool is_animating() const { return anim_.active; }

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

    const ThemePalette& theme_;
    std::string title_;
    std::wstring text_;
    size_t max_len_ = 64;
    size_t caret_ = 0;
    size_t sel_anchor_ = 0;
    float scroll_x_ = 0.0f;
    bool focused_ = false;
    bool dragging_text_ = false;
    double caret_blink_start_ = 0.0;
    PointF mouse_dip_{ -1000, -1000 };
    SpringAnim anim_;
    bool closing_ = false;
    RectF input_rect_{};
    RectF btn_ok_{};
    RectF btn_cancel_{};
    std::function<void(std::optional<std::string>)> on_done_;
};

/// Native themed context menu popup for SDK v4 plugins (lazy swapchain, theme-styled, auto-closing).
class ContextMenuPopup final : public DCompWindow {
public:
    ContextMenuPopup(GpuContext& gpu, const ThemePalette& theme);

    bool create(HINSTANCE hinst);
    void open(const MonitorInfo& mon, POINT screen_px, std::string plugin_id,
              std::vector<PluginMenuItem> items,
              std::function<void(int item_id)> on_select,
              std::function<void()> on_closed);
    void close_menu(bool immediate = false);
    void close_for_plugin(const std::string& plugin_id);
    bool is_open() const { return is_visible() && !closing_; }
    bool contains_screen_point(int sx, int sy) const;
    bool tick(double now_sec);
    bool is_animating() const { return anim_.active; }
    const std::string& owner_plugin_id() const { return owner_plugin_id_; }

protected:
    void on_render(ID2D1DeviceContext* dc, float width_dip, float height_dip) override;
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam, bool& handled) override;

private:
    struct ItemHit {
        RectF rect;
        int item_id = 0;
        bool disabled = false;
    };

    const ThemePalette& theme_;
    std::string owner_plugin_id_;
    std::vector<PluginMenuItem> items_;
    std::vector<ItemHit> hits_;
    PointF mouse_dip_{ -10000.0f, -10000.0f };
    int hovered_index_ = -1;
    bool tracking_mouse_ = false;
    SpringAnim anim_;
    bool closing_ = false;
    std::function<void(int item_id)> on_select_;
    std::function<void()> on_closed_;
};

} // namespace overgrid
