#include "plugins/plugin_manager.hpp"
#include "core/config_store.hpp"
#include "core/json.hpp"
#include "core/zip_util.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace overgrid {

namespace {

bool read_file_utf8(const fs::path& p, std::string& out) {
    try {
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs) return false;
        std::ostringstream ss;
        ss << ifs.rdbuf();
        out = ss.str();
        return true;
    } catch (...) {
        return false;
    }
}

int call_plugin_init_seh(OvergridPluginInitFn fn, const OvergridHostApi* api) {
    __try {
        return fn(api);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -999;
    }
}

void call_plugin_shutdown_seh(OvergridPluginShutdownFn fn) {
    __try {
        fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

bool parse_manifest(const fs::path& path, PluginManifest& m) {
    std::string txt;
    if (!read_file_utf8(path, txt)) return false;
    auto parsed = JsonValue::parse(txt);
    if (!parsed || !parsed->is_object()) return false;
    const auto& o = *parsed;
    if (auto* p = o.find_ci("id")) m.id = p->as_string();
    if (auto* p = o.find_ci("name")) m.name = p->as_string();
    if (auto* p = o.find_ci("version"); p && !p->as_string().empty()) m.version = p->as_string();
    if (auto* p = o.find_ci("apiVersion"); p && !p->as_string().empty()) m.api_version = p->as_string();
    if (auto* p = o.find_ci("author"); p && !p->as_string().empty()) m.author = p->as_string();
    if (auto* p = o.find_ci("description")) m.description = p->as_string();
    if (auto* p = o.find_ci("kind"); p && !p->as_string().empty()) m.kind = p->as_string();
    if (auto* p = o.find_ci("nativeDll")) m.native_dll = p->as_string();
    if (auto* p = o.find_ci("themeFile")) m.theme_file = p->as_string();
    auto read_list = [&](const char* key, std::vector<std::string>& dst) {
        if (auto* arr = o.find_ci(key); arr && arr->is_array()) {
            for (const auto& x : arr->as_array()) {
                if (x.is_string()) dst.push_back(x.as_string());
            }
        }
    };
    read_list("capabilities", m.capabilities);
    read_list("exclusiveSlots", m.exclusive_slots);
    read_list("conflictsWith", m.conflicts_with);
    if (m.name.empty()) m.name = m.id;
    return !m.id.empty();
}

} // namespace

PluginManager::PluginManager(bool safe_mode, ThemePalette& theme, HookPipeline& hooks, HostCallbacks cb)
    : safe_mode_(safe_mode), theme_(theme), hooks_(hooks), cb_(std::move(cb)) {
    hooks_.set_fault_handler([this](const std::string& pid, const std::string& reason) {
        for (auto& rec : plugins_) {
            if (rec.manifest.id == pid) {
                rec.status = PluginStatus::Faulted;
                rec.error_message = reason;
                break;
            }
        }
        disable_plugin(pid);
        if (cb_.show_notification) cb_.show_notification("Сбой плагина", pid + ": " + reason, "⚠");
    });
}

PluginManager::~PluginManager() {
    for (auto& rec : plugins_) {
        if (rec.status == PluginStatus::Active) {
            if (rec.shutdown_fn) {
                call_plugin_shutdown_seh(rec.shutdown_fn);
            }
            if (rec.module_handle) FreeLibrary(rec.module_handle);
            rec.module_handle = nullptr;
            rec.shutdown_fn = nullptr;
        }
    }
    hooks_.clear();
    theme_.clear_all_plugins();
}

int PluginManager::get_order(const std::string& id) const {
    for (size_t i = 0; i < priority_order_.size(); ++i) {
        if (priority_order_[i] == id) return static_cast<int>(i);
    }
    return 1000;
}

std::map<std::string, int> PluginManager::build_order_map() const {
    std::map<std::string, int> m;
    for (size_t i = 0; i < priority_order_.size(); ++i) m[priority_order_[i]] = static_cast<int>(i);
    return m;
}

void PluginManager::scan_directory(const std::wstring& root_dir) {
    try {
        if (!fs::exists(root_dir)) return;
        for (const auto& entry : fs::directory_iterator(root_dir)) {
            if (!entry.is_directory()) continue;
            fs::path manifest_path = entry.path() / L"plugin.json";
            if (!fs::exists(manifest_path)) continue;
            PluginManifest m;
            if (!parse_manifest(manifest_path, m)) continue;

            bool exists = false;
            for (const auto& existing : plugins_) {
                if (existing.manifest.id == m.id) { exists = true; break; }
            }
            if (exists) continue;

            PluginRecord rec;
            rec.manifest = std::move(m);
            rec.directory = entry.path().wstring();
            rec.status = PluginStatus::Disabled;

            // Check if this is a legacy C#-only DLL plugin (no themeFile and no nativeDll)
            bool has_theme = !rec.manifest.theme_file.empty();
            bool has_native = !rec.manifest.native_dll.empty();
            if (!has_theme && !has_native) {
                rec.status = PluginStatus::Incompatible;
                rec.error_message = "Требует нативную сборку v3 (C ABI DLL)";
            }

            plugins_.push_back(std::move(rec));
        }
    } catch (...) {}
}

void PluginManager::discover_plugins() {
    std::error_code ec;
    fs::create_directories(ConfigStore::plugins_dir(), ec);
    fs::create_directories(ConfigStore::plugins_data_dir(), ec);

    scan_directory(ConfigStore::plugins_dir());

    // Also discover bundled plugins next to executable if present
    wchar_t exe_path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        fs::path exe_dir = fs::path(exe_path).parent_path();
        scan_directory((exe_dir / L"Plugins").wstring());
    }

    for (const auto& rec : plugins_) {
        if (std::find(priority_order_.begin(), priority_order_.end(), rec.manifest.id) == priority_order_.end()) {
            priority_order_.push_back(rec.manifest.id);
        }
    }
}

void PluginManager::discover_and_restore(const std::vector<std::string>& enabled_ids,
                                         const std::vector<std::string>& prio) {
    priority_order_ = prio;
    discover_plugins();

    if (safe_mode_) {
        if (cb_.show_notification)
            cb_.show_notification("Безопасный режим", "Плагины не загружены (--safe-mode / Shift)", "🛡");
        return;
    }

    for (const auto& id : enabled_ids) {
        enable_plugin(id);
    }
}

bool PluginManager::load_theme_json(const std::string& plugin_id, const std::wstring& file_path) {
    std::string txt;
    if (!read_file_utf8(file_path, txt)) return false;
    auto parsed = JsonValue::parse(txt);
    if (!parsed || !parsed->is_object()) return false;

    std::map<std::string, std::string> tokens;
    for (const auto& [k, v] : parsed->as_object()) {
        if (v.is_string()) tokens[k] = v.as_string();
    }
    if (tokens.empty()) return false;
    theme_.set_plugin_layer(plugin_id, 50, get_order(plugin_id), tokens);
    return true;
}

bool PluginManager::enable_plugin(const std::string& plugin_id, std::string* error_out) {
    PluginRecord* target = nullptr;
    for (auto& rec : plugins_) {
        if (rec.manifest.id == plugin_id) { target = &rec; break; }
    }
    if (!target) {
        if (error_out) *error_out = "Плагин не найден";
        return false;
    }
    if (target->status == PluginStatus::Active) return true;
    if (target->status == PluginStatus::Incompatible) {
        if (error_out) *error_out = target->error_message;
        return false;
    }

    // Check explicit conflicts & exclusive slots
    for (const auto& other : plugins_) {
        if (other.status != PluginStatus::Active || other.manifest.id == plugin_id) continue;
        for (const auto& c : target->manifest.conflicts_with) {
            if (c == other.manifest.id) {
                target->error_message = "Конфликт с активным плагином " + other.manifest.name;
                if (error_out) *error_out = target->error_message;
                return false;
            }
        }
    }

    bool loaded_something = false;

    if (!target->manifest.theme_file.empty()) {
        fs::path theme_path = fs::path(target->directory) / utf8_to_wide(target->manifest.theme_file);
        if (fs::exists(theme_path) && load_theme_json(plugin_id, theme_path.wstring())) {
            loaded_something = true;
        }
    }

    if (!target->manifest.native_dll.empty()) {
        fs::path dll_path = fs::path(target->directory) / utf8_to_wide(target->manifest.native_dll);
        HMODULE mod = LoadLibraryW(dll_path.c_str());
        if (!mod) {
            target->status = PluginStatus::Faulted;
            target->error_message = "Не удалось загрузить DLL: " + target->manifest.native_dll;
            if (error_out) *error_out = target->error_message;
            return false;
        }

        auto init_fn = reinterpret_cast<OvergridPluginInitFn>(GetProcAddress(mod, "overgrid_plugin_init"));
        auto shut_fn = reinterpret_cast<OvergridPluginShutdownFn>(GetProcAddress(mod, "overgrid_plugin_shutdown"));
        if (!init_fn) {
            FreeLibrary(mod);
            target->status = PluginStatus::Faulted;
            target->error_message = "DLL не экспортирует overgrid_plugin_init";
            if (error_out) *error_out = target->error_message;
            return false;
        }

        fs::path data_dir = fs::path(ConfigStore::plugins_data_dir()) / utf8_to_wide(plugin_id);
        std::error_code ec;
        fs::create_directories(data_dir, ec);
        std::string data_dir_u8 = wide_to_utf8(data_dir.wstring());

        OvergridHostApi api{};
        api.abi_version = OVERGRID_PLUGIN_ABI_VERSION;
        api.host_handle = this;
        api.plugin_id = target->manifest.id.c_str();
        api.plugin_data_dir_utf8 = data_dir_u8.c_str();
        api.log_info = &PluginManager::api_log_info;
        api.log_error = &PluginManager::api_log_error;
        api.show_notification = &PluginManager::api_show_notification;
        api.register_hook = &PluginManager::api_register_hook;
        api.register_widget = &PluginManager::api_register_widget;
        api.register_dock_badge = &PluginManager::api_register_dock_badge;
        api.register_tile_action = &PluginManager::api_register_tile_action;
        api.register_tray_item = &PluginManager::api_register_tray_item;
        api.push_theme_token = &PluginManager::api_push_theme_token;
        api.request_redraw = &PluginManager::api_request_redraw;

        int rc = call_plugin_init_seh(init_fn, &api);

        if (rc != 0) {
            cleanup_plugin_registrations(plugin_id);
            FreeLibrary(mod);
            target->status = PluginStatus::Faulted;
            target->error_message = "Ошибка инициализации плагина (код " + std::to_string(rc) + ")";
            if (error_out) *error_out = target->error_message;
            return false;
        }

        target->module_handle = mod;
        target->shutdown_fn = shut_fn;
        loaded_something = true;
    }

    if (!loaded_something) {
        target->status = PluginStatus::Faulted;
        target->error_message = "Плагин не содержит themeFile или nativeDll";
        if (error_out) *error_out = target->error_message;
        return false;
    }

    target->status = PluginStatus::Active;
    target->error_message.clear();
    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
    return true;
}

void PluginManager::cleanup_plugin_registrations(const std::string& plugin_id) {
    hooks_.remove_plugin(plugin_id);
    theme_.remove_plugin(plugin_id);
    std::erase_if(widgets_, [&](const auto& w) { return w.plugin_id == plugin_id; });
    std::erase_if(dock_badges_, [&](const auto& b) { return b.plugin_id == plugin_id; });
    std::erase_if(tile_actions_, [&](const auto& a) { return a.plugin_id == plugin_id; });
    std::erase_if(tray_items_, [&](const auto& t) { return t.plugin_id == plugin_id; });
}

void PluginManager::disable_plugin(const std::string& plugin_id) {
    for (auto& rec : plugins_) {
        if (rec.manifest.id != plugin_id) continue;
        if (rec.shutdown_fn) {
            call_plugin_shutdown_seh(rec.shutdown_fn);
            rec.shutdown_fn = nullptr;
        }
        cleanup_plugin_registrations(plugin_id);
        if (rec.module_handle) {
            FreeLibrary(rec.module_handle);
            rec.module_handle = nullptr;
        }
        if (rec.status == PluginStatus::Active) rec.status = PluginStatus::Disabled;
        break;
    }
    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
}

void PluginManager::move_priority(const std::string& plugin_id, int delta) {
    auto it = std::find(priority_order_.begin(), priority_order_.end(), plugin_id);
    if (it == priority_order_.end()) return;
    int idx = static_cast<int>(it - priority_order_.begin());
    int next = std::clamp(idx + delta, 0, static_cast<int>(priority_order_.size()) - 1);
    if (idx == next) return;
    std::swap(priority_order_[idx], priority_order_[next]);
    auto order_map = build_order_map();
    theme_.update_plugin_orders(order_map);
    hooks_.update_plugin_orders(order_map);
    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
}

bool PluginManager::install_archive_or_folder(const std::wstring& path, std::string& msg_out) {
    try {
        fs::path src(path);
        fs::path temp_dir = fs::temp_directory_path() / (L"overgrid_inst_" + utf8_to_wide(generate_guid_hex()));
        bool cleanup_temp = false;
        fs::path source_root = src;

        if (fs::is_regular_file(src)) {
            std::string err;
            if (!zip_util::extract_zip(src.wstring(), temp_dir.wstring(), err)) {
                msg_out = err;
                return false;
            }
            cleanup_temp = true;
            source_root = temp_dir;
        }

        // Locate plugin.json (either at root or one nested folder inside)
        fs::path manifest_dir;
        if (fs::exists(source_root / L"plugin.json")) {
            manifest_dir = source_root;
        } else if (fs::is_directory(source_root)) {
            for (const auto& sub : fs::directory_iterator(source_root)) {
                if (sub.is_directory() && fs::exists(sub.path() / L"plugin.json")) {
                    manifest_dir = sub.path();
                    break;
                }
            }
        }

        if (manifest_dir.empty()) {
            if (cleanup_temp) { std::error_code ec; fs::remove_all(temp_dir, ec); }
            msg_out = "В архиве не найден файл plugin.json";
            return false;
        }

        PluginManifest m;
        if (!parse_manifest(manifest_dir / L"plugin.json", m)) {
            if (cleanup_temp) { std::error_code ec; fs::remove_all(temp_dir, ec); }
            msg_out = "Некорректный plugin.json";
            return false;
        }

        disable_plugin(m.id);
        std::erase_if(plugins_, [&](const PluginRecord& r) { return r.manifest.id == m.id; });

        fs::path dest = fs::path(ConfigStore::plugins_dir()) / utf8_to_wide(m.id);
        std::error_code ec;
        fs::remove_all(dest, ec);
        fs::create_directories(dest, ec);
        fs::copy(manifest_dir, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing);

        if (cleanup_temp) fs::remove_all(temp_dir, ec);

        discover_plugins();
        std::string err;
        bool ok = enable_plugin(m.id, &err);
        msg_out = ok ? ("Плагин «" + m.name + "» установлен и включён") : ("Установлен, но не активирован: " + err);
        return true;
    } catch (const std::exception& e) {
        msg_out = std::string("Ошибка установки: ") + e.what();
        return false;
    }
}

void PluginManager::reset_all(bool delete_files) {
    std::vector<std::string> ids;
    for (const auto& rec : plugins_) ids.push_back(rec.manifest.id);
    for (const auto& id : ids) disable_plugin(id);

    hooks_.clear();
    theme_.clear_all_plugins();

    if (delete_files) {
        std::error_code ec;
        fs::remove_all(ConfigStore::plugins_dir(), ec);
        fs::remove_all(ConfigStore::plugins_data_dir(), ec);
        fs::create_directories(ConfigStore::plugins_dir(), ec);
        plugins_.clear();
        priority_order_.clear();
        discover_plugins();
    }

    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
}

const RegisteredPluginWidget* PluginManager::find_widget(const std::string& full_type_id) const {
    for (const auto& w : widgets_) {
        if (w.full_type_id == full_type_id) return &w;
    }
    return nullptr;
}

std::vector<std::string> PluginManager::enabled_ids() const {
    std::vector<std::string> out;
    for (const auto& rec : plugins_) {
        if (rec.status == PluginStatus::Active) out.push_back(rec.manifest.id);
    }
    return out;
}

int PluginManager::active_count() const {
    int n = 0;
    for (const auto& rec : plugins_) {
        if (rec.status == PluginStatus::Active) ++n;
    }
    return n;
}

bool PluginManager::needs_widget_redraw(double now_sec) {
    int min_ms = 0;
    for (const auto& w : widgets_) {
        if (w.refresh_interval_ms > 0) {
            min_ms = min_ms == 0 ? w.refresh_interval_ms : std::min(min_ms, w.refresh_interval_ms);
        }
    }
    if (min_ms <= 0) return false;
    if ((now_sec - last_widget_tick_) * 1000.0 >= static_cast<double>(min_ms)) {
        last_widget_tick_ = now_sec;
        return true;
    }
    return false;
}

// --- C ABI Trampolines ---
void PluginManager::api_log_info(void*, const char* pid, const char* msg) {
    OutputDebugStringW(utf8_to_wide(std::string("[Overgrid Plugin ") + (pid ? pid : "") + "] " + (msg ? msg : "") + "\n").c_str());
}

void PluginManager::api_log_error(void*, const char* pid, const char* msg) {
    OutputDebugStringW(utf8_to_wide(std::string("[Overgrid Plugin ERROR ") + (pid ? pid : "") + "] " + (msg ? msg : "") + "\n").c_str());
}

void PluginManager::api_show_notification(void* host, const char* title, const char* msg, const char* icon) {
    auto* self = static_cast<PluginManager*>(host);
    if (self && self->cb_.show_notification) {
        self->cb_.show_notification(title ? title : "Плагин", msg ? msg : "", icon ? icon : "✦");
    }
}

void PluginManager::api_register_hook(void* host, const char* pid, OvergridHookKind kind, int priority, OvergridHookFn fn, void* ud) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !fn) return;
    self->hooks_.register_hook(pid, kind, priority, self->get_order(pid), fn, ud);
}

void PluginManager::api_register_widget(void* host, const char* pid, const OvergridWidgetDesc* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !desc || !desc->type_id) return;
    RegisteredPluginWidget w;
    w.plugin_id = pid;
    w.full_type_id = std::string(pid) + ":" + desc->type_id;
    w.display_name = desc->display_name ? desc->display_name : desc->type_id;
    w.icon_utf8 = desc->icon_utf8 ? desc->icon_utf8 : "🧩";
    w.default_width = desc->default_width > 60 ? desc->default_width : 280.0;
    w.default_height = desc->default_height > 60 ? desc->default_height : 180.0;
    w.refresh_interval_ms = desc->refresh_interval_ms;
    w.on_render = desc->on_render;
    w.on_click = desc->on_click;
    w.user_data = desc->user_data;
    self->widgets_.push_back(std::move(w));
}

void PluginManager::api_register_dock_badge(void* host, const char* pid, const char* label, const char* tip, OvergridSimpleActionFn fn, void* ud) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !label) return;
    self->dock_badges_.push_back({ pid, label, tip ? tip : "", fn, ud });
}

void PluginManager::api_register_tile_action(void* host, const char* pid, const OvergridTileActionDesc* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !desc || !desc->id) return;
    self->tile_actions_.push_back({
        pid, desc->id, desc->icon_utf8 ? desc->icon_utf8 : "✦",
        desc->tooltip_utf8 ? desc->tooltip_utf8 : desc->id,
        desc->for_windows != 0, desc->for_widgets != 0, desc->on_click, desc->user_data
    });
}

void PluginManager::api_register_tray_item(void* host, const char* pid, const char* text, OvergridSimpleActionFn fn, void* ud) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !text || !fn) return;
    self->tray_items_.push_back({ pid, text, fn, ud });
}

void PluginManager::api_push_theme_token(void* host, const char* pid, const char* token, const char* hex, int priority) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !token || !hex) return;
    self->theme_.push_plugin_token(pid, priority, self->get_order(pid), token, hex);
}

void PluginManager::api_request_redraw(void* host) {
    auto* self = static_cast<PluginManager*>(host);
    if (self && self->cb_.on_ui_refresh) self->cb_.on_ui_refresh();
}

} // namespace overgrid
