#pragma once

#include "core/theme.hpp"
#include "plugins/hook_pipeline.hpp"
#include "overgrid_plugin_sdk.h"
#include <windows.h>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace overgrid {

struct PluginManifest {
    std::string id;
    std::string name;
    std::string version = "1.0.0";
    std::string api_version = "3.0";
    std::string min_host_version;
    std::string author = "Unknown";
    std::string description;
    std::string kind = "logic"; // "theme", "widget", "logic", "bundle"
    std::string category;       // "media", "widgets", "themes", "utilities", "integrations"
    std::string native_dll;     // e.g. "my_plugin.dll"
    std::string theme_file;     // e.g. "theme.json"
    std::string repository;
    std::string homepage;
    std::string update_repo;    // optional "owner/repo" for standalone GitHub Releases updates
    std::string asset_pattern;  // optional filename match hint for GitHub Release assets
    std::vector<std::string> tags;
    std::vector<std::string> permissions;
    std::vector<std::string> capabilities;
    std::vector<std::string> exclusive_slots;
    std::vector<std::string> conflicts_with;
};

struct PluginInstallMeta {
    std::string source_registry;
    std::string update_repo;
    std::string download_url;
    std::string installed_sha256;
    std::string trust_level; // "official", "verified", "community", "local"
};

enum class PluginStatus {
    Disabled,
    Active,
    Faulted,
    Incompatible
};

struct PluginRecord {
    PluginManifest manifest;
    PluginInstallMeta install_meta;
    std::wstring directory;
    PluginStatus status = PluginStatus::Disabled;
    std::string error_message;
    bool pending_restart_update = false;
    HMODULE module_handle = nullptr;
    OvergridPluginShutdownFn shutdown_fn = nullptr;
};

struct RegisteredPluginWidget {
    std::string plugin_id;
    std::string full_type_id; // "<plugin_id>:<type_id>"
    std::string display_name;
    std::string icon_utf8;
    double default_width = 300.0;
    double default_height = 200.0;
    int refresh_interval_ms = 0;
    OvergridWidgetRenderFn on_render = nullptr;
    OvergridWidgetClickFn on_click = nullptr;
    void* user_data = nullptr;
};

struct RegisteredDockBadge {
    std::string plugin_id;
    std::string label;
    std::string tooltip;
    OvergridSimpleActionFn on_click = nullptr;
    void* user_data = nullptr;
};

struct RegisteredDockTab {
    std::string plugin_id;
    std::string full_id; // "<plugin_id>:<id>"
    std::string tooltip;
    float drawer_width = 580.0f;
    float drawer_height = 220.0f;
    OvergridDockIconRenderFn on_render_icon = nullptr;
    OvergridDockDrawerRenderFn on_render_drawer = nullptr;
    OvergridDockDrawerClickFn on_click_drawer = nullptr;
    void* user_data = nullptr;
};

struct RegisteredTileAction {
    std::string plugin_id;
    std::string id;
    std::string icon;
    std::string tooltip;
    bool for_windows = true;
    bool for_widgets = true;
    OvergridTileActionFn on_click = nullptr;
    void* user_data = nullptr;
};

struct RegisteredTrayItem {
    std::string plugin_id;
    std::string text;
    OvergridSimpleActionFn on_click = nullptr;
    void* user_data = nullptr;
};

/// Native C ABI + Zero-Code JSON Theme Plugin Manager with hot-load/unload and Circuit Breaker.
class PluginManager {
public:
    struct HostCallbacks {
        std::function<void(const std::string& title, const std::string& msg, const std::string& icon)> show_notification;
        std::function<void()> on_ui_refresh;
        std::function<void()> on_state_changed;
        std::function<void(const std::string& tile_id, double width_dip, double height_dip)> on_resize_tile;
    };

    PluginManager(bool safe_mode, ThemePalette& theme, HookPipeline& hooks, HostCallbacks cb);
    ~PluginManager();

    bool is_safe_mode() const { return safe_mode_; }

    void apply_pending_updates();
    void discover_and_restore(const std::vector<std::string>& enabled_ids,
                              const std::vector<std::string>& priority_order);
    void discover_plugins();

    bool enable_plugin(const std::string& plugin_id, std::string* error_out = nullptr);
    void disable_plugin(const std::string& plugin_id);
    void mark_plugin_faulted(const std::string& plugin_id, const std::string& reason);
    void report_runtime_fault(const std::string& plugin_id, const std::string& reason);
    void move_priority(const std::string& plugin_id, int delta);
    bool install_archive_or_folder(const std::wstring& path, std::string& msg_out);
    bool install_or_update_package(const std::wstring& archive_or_dir,
                                   const PluginInstallMeta& meta,
                                   bool auto_enable,
                                   bool& deferred_until_restart,
                                   std::string& installed_id_out,
                                   std::string& msg_out);
    bool uninstall_plugin(const std::string& plugin_id, bool& deferred_until_restart, std::string& msg_out);
    bool try_rollback_plugin(const std::string& plugin_id, std::string& msg_out);
    void reset_all(bool delete_files);

    const std::vector<PluginRecord>& plugins() const { return plugins_; }
    const PluginRecord* find_plugin(const std::string& plugin_id) const;
    const std::vector<RegisteredPluginWidget>& widgets() const { return widgets_; }
    const std::vector<RegisteredDockBadge>& dock_badges() const { return dock_badges_; }
    const std::vector<RegisteredDockTab>& dock_tabs() const { return dock_tabs_; }
    const std::vector<RegisteredTileAction>& tile_actions() const { return tile_actions_; }
    const std::vector<RegisteredTrayItem>& tray_items() const { return tray_items_; }

    const RegisteredPluginWidget* find_widget(const std::string& full_type_id) const;
    const RegisteredDockTab* find_dock_tab(const std::string& full_id) const;
    std::vector<std::string> enabled_ids() const;
    std::vector<std::string> priority_order() const { return priority_order_; }
    int active_count() const;

    // Periodic tick for plugin widgets that request refresh_interval_ms > 0
    bool needs_widget_redraw(double now_sec);

private:
    int get_order(const std::string& id) const;
    std::map<std::string, int> build_order_map() const;
    void scan_directory(const std::wstring& root_dir);
    void cleanup_plugin_registrations(const std::string& plugin_id);
    bool load_theme_json(const std::string& plugin_id, const std::wstring& file_path);

    // Static C ABI trampolines
    static void api_log_info(void* host, const char* pid, const char* msg);
    static void api_log_error(void* host, const char* pid, const char* msg);
    static void api_show_notification(void* host, const char* title, const char* msg, const char* icon);
    static void api_register_hook(void* host, const char* pid, OvergridHookKind kind, int priority, OvergridHookFn fn, void* ud);
    static void api_register_widget(void* host, const char* pid, const OvergridWidgetDesc* desc);
    static void api_register_dock_badge(void* host, const char* pid, const char* label, const char* tip, OvergridSimpleActionFn fn, void* ud);
    static void api_register_tile_action(void* host, const char* pid, const OvergridTileActionDesc* desc);
    static void api_register_tray_item(void* host, const char* pid, const char* text, OvergridSimpleActionFn fn, void* ud);
    static void api_push_theme_token(void* host, const char* pid, const char* token, const char* hex, int priority);
    static void api_request_redraw(void* host);
    static void api_resize_tile(void* host, const char* tile_id, double width_dip, double height_dip);
    static void api_register_dock_tab(void* host, const char* pid, const OvergridDockTabDesc* desc);

    bool safe_mode_ = false;
    ThemePalette& theme_;
    HookPipeline& hooks_;
    HostCallbacks cb_;

    std::vector<PluginRecord> plugins_;
    std::vector<std::string> priority_order_;
    std::vector<RegisteredPluginWidget> widgets_;
    std::vector<RegisteredDockBadge> dock_badges_;
    std::vector<RegisteredDockTab> dock_tabs_;
    std::vector<RegisteredTileAction> tile_actions_;
    std::vector<RegisteredTrayItem> tray_items_;
    double last_widget_tick_ = 0.0;
};

} // namespace overgrid
