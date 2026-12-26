#include "plugins/plugin_manager.hpp"
#include "core/config_store.hpp"
#include "core/crash_guard.hpp"
#include "core/json.hpp"
#include "core/zip_util.hpp"
#include <algorithm>
#include <cstdio>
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

struct PluginInitSehInfo {
    DWORD exception_code = 0;
    uintptr_t exception_addr = 0;
    uintptr_t fault_addr = 0;
    bool has_fault_addr = false;
};

DWORD capture_plugin_init_seh(EXCEPTION_POINTERS* ep, PluginInitSehInfo* info) {
    if (ep && ep->ExceptionRecord && info) {
        info->exception_code = ep->ExceptionRecord->ExceptionCode;
        info->exception_addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
        if ((info->exception_code == EXCEPTION_ACCESS_VIOLATION ||
             info->exception_code == EXCEPTION_IN_PAGE_ERROR) &&
            ep->ExceptionRecord->NumberParameters >= 2) {
            info->fault_addr = static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1]);
            info->has_fault_addr = true;
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

int call_plugin_init_seh(OvergridPluginInitFn fn, const OvergridHostApi* api, PluginInitSehInfo* info) {
    __try {
        return fn(api);
    } __except (capture_plugin_init_seh(GetExceptionInformation(), info)) {
        return -999;
    }
}

HMODULE load_library_seh(const wchar_t* path, PluginInitSehInfo* info, bool* seh_crashed) {
    if (seh_crashed) *seh_crashed = false;
    __try {
        return LoadLibraryW(path);
    } __except (capture_plugin_init_seh(GetExceptionInformation(), info)) {
        if (seh_crashed) *seh_crashed = true;
        return nullptr;
    }
}

const char* seh_exception_name(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:     return "Access Violation";
        case 0xE06D7363u:                    return "C++ Exception";
        case EXCEPTION_ILLEGAL_INSTRUCTION:  return "Illegal Instruction";
        case EXCEPTION_STACK_OVERFLOW:       return "Stack Overflow";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:   return "Divide by Zero";
        case EXCEPTION_IN_PAGE_ERROR:        return "In-Page Error";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:return "Bounds Exceeded";
        case STATUS_HEAP_CORRUPTION:         return "Heap Corruption";
        default:                             return nullptr;
    }
}

std::string format_plugin_seh_error(const PluginInitSehInfo& info, HMODULE plugin_mod, const std::string& dll_name) {
    char hex_code[32]{};
    std::snprintf(hex_code, sizeof(hex_code), "0x%08lX", static_cast<unsigned long>(info.exception_code));

    std::string msg = "Сбой инициализации: ";
    msg += hex_code;

    if (const char* name = seh_exception_name(info.exception_code)) {
        msg += " (";
        msg += name;
        if (info.has_fault_addr) {
            char fault_buf[32]{};
            std::snprintf(fault_buf, sizeof(fault_buf), ", addr 0x%llX", static_cast<unsigned long long>(info.fault_addr));
            msg += fault_buf;
        }
        msg += ")";
    }

    if (info.exception_addr != 0) {
        HMODULE fault_mod = nullptr;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(info.exception_addr),
                &fault_mod) && fault_mod) {
            uintptr_t rva = info.exception_addr - reinterpret_cast<uintptr_t>(fault_mod);
            std::string mod_name = dll_name;
            if (fault_mod != plugin_mod) {
                wchar_t mod_path[MAX_PATH]{};
                if (GetModuleFileNameW(fault_mod, mod_path, MAX_PATH) > 0) {
                    mod_name = wide_to_utf8(fs::path(mod_path).filename().wstring());
                } else {
                    mod_name = "module";
                }
            }
            char loc_buf[64]{};
            std::snprintf(loc_buf, sizeof(loc_buf), "+0x%llX", static_cast<unsigned long long>(rva));
            msg += " @ " + mod_name + loc_buf;
        } else {
            char addr_buf[32]{};
            std::snprintf(addr_buf, sizeof(addr_buf), " @ 0x%llX", static_cast<unsigned long long>(info.exception_addr));
            msg += addr_buf;
        }
    }
    return msg;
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
        report_runtime_fault(pid, reason);
    });
}

PluginManager::~PluginManager() {
    for (auto& rec : plugins_) {
        if (rec.status == PluginStatus::Active) {
            crash_guard::begin_plugin_unload(rec.manifest.id, rec.manifest.name);
            {
                crash_guard::PluginCallScope scope(rec.manifest.id.c_str(), rec.manifest.name.c_str());
                if (rec.shutdown_fn) {
                    call_plugin_shutdown_seh(rec.shutdown_fn);
                }
                if (rec.module_handle) FreeLibrary(rec.module_handle);
            }
            crash_guard::unregister_plugin_module(rec.manifest.id);
            crash_guard::end_plugin_unload();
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

    crash_guard::begin_plugin_load(target->manifest.id, target->manifest.name);
    struct LoadBreadcrumbGuard {
        ~LoadBreadcrumbGuard() { crash_guard::end_plugin_load(); }
    } load_guard;

    if (!target->manifest.theme_file.empty()) {
        fs::path theme_path = fs::path(target->directory) / utf8_to_wide(target->manifest.theme_file);
        if (fs::exists(theme_path) && load_theme_json(plugin_id, theme_path.wstring())) {
            loaded_something = true;
        }
    }

    if (!target->manifest.native_dll.empty()) {
        fs::path dll_path = fs::path(target->directory) / utf8_to_wide(target->manifest.native_dll);
        PluginInitSehInfo load_seh{};
        bool dllmain_crashed = false;
        HMODULE mod = nullptr;
        {
            crash_guard::PluginCallScope scope(target->manifest.id.c_str(), target->manifest.name.c_str());
            mod = load_library_seh(dll_path.c_str(), &load_seh, &dllmain_crashed);
        }
        if (!mod) {
            target->status = PluginStatus::Faulted;
            if (dllmain_crashed && load_seh.exception_code != 0) {
                target->error_message = format_plugin_seh_error(load_seh, nullptr, target->manifest.native_dll);
            } else {
                DWORD win_err = GetLastError();
                target->error_message = "Не удалось загрузить DLL: " + target->manifest.native_dll +
                                        " (Win32 код " + std::to_string(win_err) + ")";
            }
            api_log_error(this, target->manifest.id.c_str(), target->error_message.c_str());
            if (error_out) *error_out = target->error_message;
            if (cb_.on_state_changed) cb_.on_state_changed();
            return false;
        }

        crash_guard::register_plugin_module(target->manifest.id, target->manifest.name, mod, target->directory);

        auto init_fn = reinterpret_cast<OvergridPluginInitFn>(GetProcAddress(mod, "overgrid_plugin_init"));
        auto shut_fn = reinterpret_cast<OvergridPluginShutdownFn>(GetProcAddress(mod, "overgrid_plugin_shutdown"));
        if (!init_fn) {
            crash_guard::unregister_plugin_module(target->manifest.id);
            FreeLibrary(mod);
            target->status = PluginStatus::Faulted;
            target->error_message = "DLL не экспортирует overgrid_plugin_init";
            if (error_out) *error_out = target->error_message;
            if (cb_.on_state_changed) cb_.on_state_changed();
            return false;
        }

        fs::path data_dir = fs::path(ConfigStore::plugins_data_dir()) / utf8_to_wide(plugin_id);
        std::error_code ec;
        fs::create_directories(data_dir, ec);
        std::string data_dir_u8 = wide_to_utf8(data_dir.wstring());

        OvergridHostApi api{};
        api.abi_version = OVERGRID_PLUGIN_ABI_VERSION_V4;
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
        api.resize_tile = &PluginManager::api_resize_tile;
        api.register_dock_tab = &PluginManager::api_register_dock_tab;

        PluginInitSehInfo seh_info{};
        int rc = 0;
        {
            crash_guard::PluginCallScope scope(target->manifest.id.c_str(), target->manifest.name.c_str());
            rc = call_plugin_init_seh(init_fn, &api, &seh_info);
        }

        if (rc != 0) {
            std::string err_msg;
            if (rc == -999 && seh_info.exception_code != 0) {
                err_msg = format_plugin_seh_error(seh_info, mod, target->manifest.native_dll);
            } else {
                err_msg = "Ошибка инициализации плагина (код " + std::to_string(rc) + ")";
            }
            api_log_error(this, target->manifest.id.c_str(), err_msg.c_str());
            cleanup_plugin_registrations(plugin_id);
            crash_guard::unregister_plugin_module(target->manifest.id);
            FreeLibrary(mod);
            target->status = PluginStatus::Faulted;
            target->error_message = std::move(err_msg);
            if (error_out) *error_out = target->error_message;
            if (cb_.on_state_changed) cb_.on_state_changed();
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
    std::erase_if(dock_tabs_, [&](const auto& t) { return t.plugin_id == plugin_id; });
    std::erase_if(tile_actions_, [&](const auto& a) { return a.plugin_id == plugin_id; });
    std::erase_if(tray_items_, [&](const auto& t) { return t.plugin_id == plugin_id; });
}

void PluginManager::disable_plugin(const std::string& plugin_id) {
    for (auto& rec : plugins_) {
        if (rec.manifest.id != plugin_id) continue;
        bool had_native = (rec.shutdown_fn != nullptr || rec.module_handle != nullptr);
        if (had_native) {
            crash_guard::begin_plugin_unload(rec.manifest.id, rec.manifest.name);
        }
        {
            crash_guard::PluginCallScope scope(rec.manifest.id.c_str(), rec.manifest.name.c_str());
            if (rec.shutdown_fn) {
                call_plugin_shutdown_seh(rec.shutdown_fn);
                rec.shutdown_fn = nullptr;
            }
            cleanup_plugin_registrations(plugin_id);
            if (rec.module_handle) {
                FreeLibrary(rec.module_handle);
                rec.module_handle = nullptr;
            }
        }
        crash_guard::unregister_plugin_module(rec.manifest.id);
        if (had_native) {
            crash_guard::end_plugin_unload();
        }
        if (rec.status == PluginStatus::Active) rec.status = PluginStatus::Disabled;
        break;
    }
    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
}

void PluginManager::mark_plugin_faulted(const std::string& plugin_id, const std::string& reason) {
    for (auto& rec : plugins_) {
        if (rec.manifest.id == plugin_id) {
            rec.status = PluginStatus::Faulted;
            rec.error_message = reason;
            break;
        }
    }
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
}

void PluginManager::report_runtime_fault(const std::string& plugin_id, const std::string& reason) {
    std::string display_name = plugin_id;
    for (auto& rec : plugins_) {
        if (rec.manifest.id == plugin_id) {
            display_name = rec.manifest.name.empty() ? plugin_id : rec.manifest.name;
            rec.status = PluginStatus::Faulted;
            rec.error_message = reason;
            break;
        }
    }
    api_log_error(this, plugin_id.c_str(), reason.c_str());
    disable_plugin(plugin_id);
    if (cb_.show_notification) {
        cb_.show_notification("Сбой плагина — отключён", display_name + ": " + reason, "⚠");
    }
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

const RegisteredDockTab* PluginManager::find_dock_tab(const std::string& full_id) const {
    for (const auto& t : dock_tabs_) {
        if (t.full_id == full_id) return &t;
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

void PluginManager::api_resize_tile(void* host, const char* tile_id, double width_dip, double height_dip) {
    auto* self = static_cast<PluginManager*>(host);
    if (self && tile_id && self->cb_.on_resize_tile) {
        self->cb_.on_resize_tile(tile_id, width_dip, height_dip);
    }
}

void PluginManager::api_register_dock_tab(void* host, const char* pid, const OvergridDockTabDesc* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !desc || !desc->id || !desc->on_render_drawer) return;
    RegisteredDockTab tab;
    tab.plugin_id = pid;
    tab.full_id = std::string(pid) + ":" + desc->id;
    tab.tooltip = desc->tooltip_utf8 ? desc->tooltip_utf8 : desc->id;
    tab.drawer_width = std::clamp(desc->drawer_width > 100.0f ? desc->drawer_width : 580.0f, 320.0f, 820.0f);
    tab.drawer_height = std::clamp(desc->drawer_height > 80.0f ? desc->drawer_height : 220.0f, 120.0f, 540.0f);
    tab.on_render_icon = desc->on_render_icon;
    tab.on_render_drawer = desc->on_render_drawer;
    tab.on_click_drawer = desc->on_click_drawer;
    tab.user_data = desc->user_data;
    self->dock_tabs_.push_back(std::move(tab));
}

} // namespace overgrid
