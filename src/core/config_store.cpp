#include "core/config_store.hpp"
#include "core/json.hpp"
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace overgrid {

namespace {

TileItem tile_from_json(const JsonValue& v) {
    TileItem t;
    if (auto* p = v.find_ci("Id"); p && p->is_string() && !p->as_string().empty()) t.id = p->as_string();
    if (auto* p = v.find_ci("Row")) t.row = p->as_int(0);
    if (auto* p = v.find_ci("Col")) t.col = p->as_int(0);
    if (auto* p = v.find_ci("RowSpan")) t.row_span = std::max(1, p->as_int(1));
    if (auto* p = v.find_ci("ColSpan")) t.col_span = std::max(1, p->as_int(1));
    if (auto* p = v.find_ci("Kind")) {
        t.kind = p->is_string()
            ? grid_layout::tile_kind_from_string_or_int(p->as_string(), 0)
            : grid_layout::tile_kind_from_string_or_int("", p->as_int(0));
    }
    if (auto* p = v.find_ci("Title")) t.title = p->as_string();
    if (auto* p = v.find_ci("CustomWidth"); p && p->is_number()) t.custom_width = p->as_double();
    if (auto* p = v.find_ci("CustomHeight"); p && p->is_number()) t.custom_height = p->as_double();
    if (auto* p = v.find_ci("IsFreePositioned")) t.is_free_positioned = p->as_bool(false);
    if (auto* p = v.find_ci("FreeX")) t.free_x = p->as_double(0.0);
    if (auto* p = v.find_ci("FreeY")) t.free_y = p->as_double(0.0);
    if (auto* p = v.find_ci("AnchorOverride"); p && p->is_bool()) t.anchor_override = p->as_bool();
    if (auto* p = v.find_ci("VisibleWhenHidden")) t.visible_when_hidden = p->as_bool(true);
    if (auto* p = v.find_ci("HiddenOpacityOverride"); p && p->is_number()) t.hidden_opacity_override = p->as_int();
    if (auto* p = v.find_ci("NotesText")) t.notes_text = p->as_string();
    if (auto* p = v.find_ci("TimerPresetSeconds")) t.timer_preset_seconds = std::max(10, p->as_int(300));
    if (auto* p = v.find_ci("PluginWidgetTypeId"); p && p->is_string()) t.plugin_widget_type_id = p->as_string();
    if (auto* p = v.find_ci("PluginWidgetState"); p && p->is_object()) {
        for (const auto& [k, val] : p->as_object()) {
            if (val.is_string()) t.plugin_widget_state[k] = val.as_string();
        }
    }
    if (auto* p = v.find_ci("PluginState"); p && p->is_object()) {
        for (const auto& [k, val] : p->as_object()) {
            if (val.is_string()) t.plugin_state[k] = val.as_string();
        }
    }
    if (auto* p = v.find_ci("LastProcessName"); p && p->is_string()) t.last_process_name = p->as_string();
    if (auto* p = v.find_ci("LastWindowTitleHint"); p && p->is_string()) t.last_window_title_hint = p->as_string();
    t.window_handle = nullptr;
    return t;
}

JsonValue tile_to_json(const TileItem& t) {
    JsonValue obj = JsonValue::Object{};
    obj["Id"] = t.id;
    obj["Row"] = t.row;
    obj["Col"] = t.col;
    obj["RowSpan"] = t.row_span;
    obj["ColSpan"] = t.col_span;
    obj["Kind"] = static_cast<int>(t.kind);
    obj["Title"] = t.title;
    if (t.custom_width) obj["CustomWidth"] = *t.custom_width;
    else obj["CustomWidth"] = nullptr;
    if (t.custom_height) obj["CustomHeight"] = *t.custom_height;
    else obj["CustomHeight"] = nullptr;
    obj["IsFreePositioned"] = t.is_free_positioned;
    obj["FreeX"] = t.free_x;
    obj["FreeY"] = t.free_y;
    if (t.anchor_override) obj["AnchorOverride"] = *t.anchor_override;
    else obj["AnchorOverride"] = nullptr;
    obj["VisibleWhenHidden"] = t.visible_when_hidden;
    if (t.hidden_opacity_override) obj["HiddenOpacityOverride"] = *t.hidden_opacity_override;
    else obj["HiddenOpacityOverride"] = nullptr;
    obj["NotesText"] = t.notes_text;
    obj["TimerPresetSeconds"] = t.timer_preset_seconds;
    obj["PluginWidgetTypeId"] = t.plugin_widget_type_id.empty() ? JsonValue(nullptr) : JsonValue(t.plugin_widget_type_id);
    JsonValue::Object state_obj;
    for (const auto& [k, v] : t.plugin_widget_state) state_obj[k] = v;
    obj["PluginWidgetState"] = std::move(state_obj);
    if (!t.plugin_state.empty()) {
        JsonValue::Object pstate_obj;
        for (const auto& [k, v] : t.plugin_state) pstate_obj[k] = v;
        obj["PluginState"] = std::move(pstate_obj);
    }
    obj["LastProcessName"] = t.last_process_name.empty() ? JsonValue(nullptr) : JsonValue(t.last_process_name);
    obj["LastWindowTitleHint"] = t.last_window_title_hint.empty() ? JsonValue(nullptr) : JsonValue(t.last_window_title_hint);
    return obj;
}

BoardConfig board_from_json(const JsonValue& v) {
    BoardConfig b;
    if (auto* p = v.find_ci("Id"); p && p->is_string() && !p->as_string().empty()) b.id = p->as_string();
    if (auto* p = v.find_ci("Name"); p && p->is_string()) b.name = p->as_string();
    if (auto* p = v.find_ci("IsBoardMode")) b.is_board_mode = p->as_bool(false);
    if (auto* p = v.find_ci("GridColumns")) b.grid_columns = p->as_int(6);
    if (auto* p = v.find_ci("GridRows")) b.grid_rows = p->as_int(2);
    if (auto* p = v.find_ci("AnchorToScreenByDefault")) b.anchor_to_screen_by_default = p->as_bool(false);
    if (auto* p = v.find_ci("ColumnWeights"); p && p->is_array()) {
        b.column_weights.clear();
        for (const auto& x : p->as_array()) b.column_weights.push_back(x.as_double(1.0));
    }
    if (auto* p = v.find_ci("RowWeights"); p && p->is_array()) {
        b.row_weights.clear();
        for (const auto& x : p->as_array()) b.row_weights.push_back(x.as_double(1.0));
    }
    if (auto* p = v.find_ci("Tiles"); p && p->is_array()) {
        b.tiles.clear();
        for (const auto& x : p->as_array()) {
            if (x.is_object()) b.tiles.push_back(tile_from_json(x));
        }
    }
    b.ensure_valid();
    return b;
}

JsonValue board_to_json(const BoardConfig& b) {
    JsonValue obj = JsonValue::Object{};
    obj["Id"] = b.id;
    obj["Name"] = b.name;
    obj["IsBoardMode"] = b.is_board_mode;
    obj["GridColumns"] = b.grid_columns;
    obj["GridRows"] = b.grid_rows;
    obj["AnchorToScreenByDefault"] = b.anchor_to_screen_by_default;
    JsonValue::Array cw, rw, tiles;
    for (double w : b.column_weights) cw.emplace_back(w);
    for (double h : b.row_weights) rw.emplace_back(h);
    for (const auto& t : b.tiles) tiles.push_back(tile_to_json(t));
    obj["ColumnWeights"] = std::move(cw);
    obj["RowWeights"] = std::move(rw);
    obj["Tiles"] = std::move(tiles);
    return obj;
}

JsonValue config_to_json(const OverlayConfig& c) {
    JsonValue obj = JsonValue::Object{};
    obj["SchemaVersion"] = OverlayConfig::CurrentSchemaVersion;
    obj["ActiveBoardId"] = c.active_board_id;
    obj["HotkeyModifiers"] = c.hotkey_modifiers;
    obj["HotkeyVirtualKey"] = c.hotkey_vk;
    obj["HotkeyDisplay"] = c.hotkey_display;
    obj["CaptureWindowHotkeyModifiers"] = c.capture_hotkey_modifiers;
    obj["CaptureWindowHotkeyVirtualKey"] = c.capture_hotkey_vk;
    obj["CaptureWindowHotkeyDisplay"] = c.capture_hotkey_display;
    obj["DragHotkeyVirtualKey"] = c.drag_hotkey_vk;
    obj["DragHotkeyDisplay"] = c.drag_hotkey_display;
    obj["ControlsHotkeyVirtualKey"] = c.controls_hotkey_vk;
    obj["ControlsHotkeyDisplay"] = c.controls_hotkey_display;
    obj["HiddenOpacity"] = c.hidden_opacity;
    obj["OpenBackdropOpacity"] = c.open_backdrop_opacity;
    obj["MonitorIndex"] = c.monitor_index;
    obj["DockBarEdge"] = grid_layout::dock_edge_to_string(c.dock_bar_edge);
    obj["DockBarAutoHide"] = c.dock_bar_auto_hide;
    obj["NotificationMode"] = c.notification_mode == NotificationDisplayMode::OverlayOnly ? "OverlayOnly" : "Always";
    obj["ShowBackdropDots"] = c.show_backdrop_dots;
    obj["SyncWindowDuringDrag"] = c.sync_window_during_drag;
    obj["AutoUpdate"] = c.auto_update;
    const char* controls_mode_str = "AltHovered";
    if (c.tile_controls_mode == TileControlsDisplayMode::AltAll) controls_mode_str = "AltAll";
    else if (c.tile_controls_mode == TileControlsDisplayMode::Always) controls_mode_str = "Always";
    obj["TileControlsMode"] = controls_mode_str;

    JsonValue plugins = JsonValue::Object{};
    JsonValue::Array enabled, prio, regs;
    for (const auto& id : c.plugins.enabled_ids) enabled.emplace_back(id);
    for (const auto& id : c.plugins.priority_order) prio.emplace_back(id);
    for (const auto& url : c.plugins.registry_urls) {
        if (!url.empty()) regs.emplace_back(url);
    }
    plugins["EnabledIds"] = std::move(enabled);
    plugins["PriorityOrder"] = std::move(prio);
    plugins["AutoUpdatePlugins"] = c.plugins.auto_update_plugins;
    plugins["RegistryUrls"] = std::move(regs);
    obj["Plugins"] = std::move(plugins);

    JsonValue::Array boards;
    for (const auto& b : c.boards) boards.push_back(board_to_json(b));
    obj["Boards"] = std::move(boards);
    return obj;
}

} // namespace

ConfigStore::ConfigStore() {
    worker_ = std::thread([this] { worker_loop(); });
}

ConfigStore::~ConfigStore() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

std::wstring ConfigStore::app_data_dir() {
    PWSTR raw = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw) {
        base = raw;
        CoTaskMemFree(raw);
    }
    if (base.empty()) base = L".";
    return (fs::path(base) / L"GridOverlay").wstring();
}

std::wstring ConfigStore::config_file_path() {
    return (fs::path(app_data_dir()) / L"config.json").wstring();
}

std::wstring ConfigStore::plugins_dir() {
    return (fs::path(app_data_dir()) / L"plugins").wstring();
}

std::wstring ConfigStore::plugins_data_dir() {
    return (fs::path(app_data_dir()) / L"plugins-data").wstring();
}

std::wstring ConfigStore::pending_plugin_updates_dir() {
    return (fs::path(app_data_dir()) / L"pending-plugin-updates").wstring();
}

std::wstring ConfigStore::plugin_backup_dir() {
    return (fs::path(app_data_dir()) / L"plugins-backup").wstring();
}

std::wstring ConfigStore::registry_cache_path() {
    return (fs::path(app_data_dir()) / L"registry_cache.json").wstring();
}

OverlayConfig ConfigStore::load() {
    OverlayConfig cfg;
    try {
        auto path = config_file_path();
        if (fs::exists(path)) {
            std::ifstream ifs(path, std::ios::binary);
            std::ostringstream ss;
            ss << ifs.rdbuf();
            auto parsed = JsonValue::parse(ss.str());
            if (parsed && parsed->is_object()) {
                const auto& root = *parsed;
                if (auto* boards = root.find_ci("Boards"); boards && boards->is_array() && !boards->as_array().empty()) {
                    // v2 schema
                    if (auto* p = root.find_ci("ActiveBoardId")) cfg.active_board_id = p->as_string();
                    if (auto* p = root.find_ci("HotkeyModifiers")) cfg.hotkey_modifiers = p->as_uint(MOD_CONTROL | MOD_SHIFT);
                    if (auto* p = root.find_ci("HotkeyVirtualKey")) cfg.hotkey_vk = p->as_uint(VK_SPACE);
                    if (auto* p = root.find_ci("HotkeyDisplay")) cfg.hotkey_display = p->as_string();
                    if (auto* p = root.find_ci("CaptureWindowHotkeyModifiers")) cfg.capture_hotkey_modifiers = p->as_uint(MOD_CONTROL | MOD_SHIFT);
                    if (auto* p = root.find_ci("CaptureWindowHotkeyVirtualKey")) cfg.capture_hotkey_vk = p->as_uint(0x47);
                    if (auto* p = root.find_ci("CaptureWindowHotkeyDisplay")) cfg.capture_hotkey_display = p->as_string();
                    if (auto* p = root.find_ci("DragHotkeyVirtualKey")) cfg.drag_hotkey_vk = p->as_uint(VK_SPACE);
                    if (auto* p = root.find_ci("DragHotkeyDisplay")) cfg.drag_hotkey_display = p->as_string();
                    if (auto* p = root.find_ci("ControlsHotkeyVirtualKey")) cfg.controls_hotkey_vk = p->as_uint(VK_MENU);
                    if (auto* p = root.find_ci("ControlsHotkeyDisplay")) cfg.controls_hotkey_display = p->as_string();
                    if (auto* p = root.find_ci("HiddenOpacity")) cfg.hidden_opacity = p->as_int(35);
                    if (auto* p = root.find_ci("OpenBackdropOpacity")) cfg.open_backdrop_opacity = p->as_int(75);
                    if (auto* p = root.find_ci("MonitorIndex")) cfg.monitor_index = p->as_int(0);
                    if (auto* p = root.find_ci("DockBarEdge")) {
                        cfg.dock_bar_edge = p->is_string()
                            ? grid_layout::dock_edge_from_string(p->as_string())
                            : static_cast<DockEdge>(std::clamp(p->as_int(0), 0, 3));
                    }
                    if (auto* p = root.find_ci("DockBarAutoHide")) cfg.dock_bar_auto_hide = p->as_bool(false);
                    if (auto* p = root.find_ci("NotificationMode")) {
                        if (p->is_string()) {
                            cfg.notification_mode = to_lower_ascii(p->as_string()) == "overlayonly"
                                ? NotificationDisplayMode::OverlayOnly
                                : NotificationDisplayMode::Always;
                        } else {
                            cfg.notification_mode = p->as_int(0) == 1
                                ? NotificationDisplayMode::OverlayOnly
                                : NotificationDisplayMode::Always;
                        }
                    }
                    if (auto* p = root.find_ci("ShowBackdropDots")) cfg.show_backdrop_dots = p->as_bool(true);
                    if (auto* p = root.find_ci("SyncWindowDuringDrag")) cfg.sync_window_during_drag = p->as_bool(true);
                    if (auto* p = root.find_ci("AutoUpdate")) cfg.auto_update = p->as_bool(true);
                    if (auto* p = root.find_ci("TileControlsMode")) {
                        if (p->is_string()) {
                            std::string mode_s = to_lower_ascii(p->as_string());
                            if (mode_s == "altall") cfg.tile_controls_mode = TileControlsDisplayMode::AltAll;
                            else if (mode_s == "always") cfg.tile_controls_mode = TileControlsDisplayMode::Always;
                            else cfg.tile_controls_mode = TileControlsDisplayMode::AltHovered;
                        } else {
                            int v = std::clamp(p->as_int(0), 0, 2);
                            cfg.tile_controls_mode = static_cast<TileControlsDisplayMode>(v);
                        }
                    }
                    if (auto* pl = root.find_ci("Plugins"); pl && pl->is_object()) {
                        if (auto* en = pl->find_ci("EnabledIds"); en && en->is_array()) {
                            for (const auto& x : en->as_array()) {
                                if (x.is_string()) cfg.plugins.enabled_ids.push_back(x.as_string());
                            }
                        }
                        if (auto* pr = pl->find_ci("PriorityOrder"); pr && pr->is_array()) {
                            for (const auto& x : pr->as_array()) {
                                if (x.is_string()) cfg.plugins.priority_order.push_back(x.as_string());
                            }
                        }
                        if (auto* au = pl->find_ci("AutoUpdatePlugins")) {
                            cfg.plugins.auto_update_plugins = au->as_bool(true);
                        }
                        if (auto* ru = pl->find_ci("RegistryUrls"); ru && ru->is_array()) {
                            for (const auto& x : ru->as_array()) {
                                if (x.is_string() && !x.as_string().empty()) {
                                    cfg.plugins.registry_urls.push_back(x.as_string());
                                }
                            }
                        }
                    }
                    cfg.boards.clear();
                    for (const auto& b : boards->as_array()) {
                        if (b.is_object()) cfg.boards.push_back(board_from_json(b));
                    }
                    cfg.ensure_valid();
                    return cfg;
                } else {
                    // Seamless v1 -> v2 migration
                    BoardConfig migrated = board_from_json(root);
                    migrated.name = "Основная";
                    if (auto* p = root.find_ci("HotkeyModifiers"); p && p->as_uint() != 0) cfg.hotkey_modifiers = p->as_uint();
                    if (auto* p = root.find_ci("HotkeyVirtualKey"); p && p->as_uint() != 0) cfg.hotkey_vk = p->as_uint();
                    if (auto* p = root.find_ci("HotkeyDisplay"); p && !p->as_string().empty()) cfg.hotkey_display = p->as_string();
                    if (auto* p = root.find_ci("HiddenOpacity")) cfg.hidden_opacity = p->as_int(35);
                    if (auto* p = root.find_ci("OpenBackdropOpacity")) cfg.open_backdrop_opacity = p->as_int(75);
                    if (auto* p = root.find_ci("MonitorIndex")) cfg.monitor_index = p->as_int(0);
                    cfg.active_board_id = migrated.id;
                    cfg.boards.push_back(std::move(migrated));
                    cfg.ensure_valid();
                    save_async(cfg);
                    return cfg;
                }
            }
        }
    } catch (...) {
        // Fallback to defaults
    }

    cfg.ensure_valid();
    return cfg;
}

void ConfigStore::save_async(const OverlayConfig& cfg) {
    {
        std::lock_guard lock(mutex_);
        pending_cfg_ = cfg;
        has_pending_ = true;
        due_time_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(350);
    }
    cv_.notify_one();
}

void ConfigStore::save_now(const OverlayConfig& cfg) {
    OverlayConfig copy = cfg;
    copy.ensure_valid();
    std::string serialized = config_to_json(copy).dump(true, 2);
    {
        std::lock_guard lock(mutex_);
        has_pending_ = false;
        pending_cfg_.reset();
    }
    write_atomic_utf8(config_file_path(), serialized);
}

void ConfigStore::worker_loop() {
    std::unique_lock lock(mutex_);
    while (true) {
        if (stopping_) {
            if (has_pending_ && pending_cfg_) {
                OverlayConfig copy = std::move(*pending_cfg_);
                pending_cfg_.reset();
                has_pending_ = false;
                lock.unlock();
                copy.ensure_valid();
                write_atomic_utf8(config_file_path(), config_to_json(copy).dump(true, 2));
                lock.lock();
            }
            break;
        }
        if (!has_pending_) {
            cv_.wait(lock, [this] { return stopping_ || has_pending_; });
            continue;
        }
        auto now = std::chrono::steady_clock::now();
        if (now < due_time_) {
            cv_.wait_until(lock, due_time_);
            continue;
        }
        OverlayConfig copy = std::move(*pending_cfg_);
        pending_cfg_.reset();
        has_pending_ = false;
        lock.unlock();
        copy.ensure_valid();
        write_atomic_utf8(config_file_path(), config_to_json(copy).dump(true, 2));
        lock.lock();
    }
}

void ConfigStore::write_atomic_utf8(const std::wstring& path, const std::string& content) {
    try {
        fs::path p(path);
        fs::create_directories(p.parent_path());
        fs::path tmp = p;
        tmp += L".tmp";
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
            ofs.flush();
        }
        MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } catch (...) {
        // Ignore filesystem write errors
    }
}

} // namespace overgrid
