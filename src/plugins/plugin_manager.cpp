#include "plugins/plugin_manager.hpp"
#include "core/config_store.hpp"
#include "core/crash_guard.hpp"
#include "core/json.hpp"
#include "core/updater.hpp"
#include "core/version.hpp"
#include "core/zip_util.hpp"
#include <algorithm>
#include <cstddef>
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

bool call_tile_created_seh(OvergridWidgetTileCreatedFn fn, const char* tile_id, const OvergridTileSnapshot* snap,
                           void* ud, DWORD* exc_code_out) {
    __try {
        fn(tile_id, snap, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_tile_destroyed_seh(OvergridWidgetTileDestroyedFn fn, const char* tile_id,
                             void* ud, DWORD* exc_code_out) {
    __try {
        fn(tile_id, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_tile_vis_seh(OvergridWidgetVisChangedFn fn, const char* tile_id, OvergridTileVisibility vis,
                       int hud_opacity, int is_click_through, void* ud, DWORD* exc_code_out) {
    __try {
        fn(tile_id, vis, hud_opacity, is_click_through, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_menu_select_seh(OvergridMenuSelectFn fn, int item_id, void* ud, DWORD* exc_code_out) {
    __try {
        fn(item_id, ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

bool call_hotkey_trigger_seh(OvergridSimpleActionFn fn, void* ud, DWORD* exc_code_out) {
    __try {
        fn(ud);
        return true;
    } __except (
        exc_code_out ? (*exc_code_out = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) : EXCEPTION_EXECUTE_HANDLER
    ) {
        return false;
    }
}

std::string format_runtime_seh_msg(const char* what, DWORD code) {
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "Сбой в %s (0x%08lX)", what, static_cast<unsigned long>(code));
    return buf;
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
    if (auto* p = o.find_ci("minHostVersion")) m.min_host_version = p->as_string();
    if (auto* p = o.find_ci("author"); p && !p->as_string().empty()) m.author = p->as_string();
    if (auto* p = o.find_ci("description")) m.description = p->as_string();
    if (auto* p = o.find_ci("kind"); p && !p->as_string().empty()) m.kind = p->as_string();
    if (auto* p = o.find_ci("category")) m.category = p->as_string();
    if (auto* p = o.find_ci("nativeDll")) m.native_dll = p->as_string();
    if (auto* p = o.find_ci("themeFile")) m.theme_file = p->as_string();
    if (auto* p = o.find_ci("repository")) m.repository = p->as_string();
    if (auto* p = o.find_ci("homepage")) m.homepage = p->as_string();
    if (auto* p = o.find_ci("updateRepo")) m.update_repo = p->as_string();
    if (auto* p = o.find_ci("assetPattern")) m.asset_pattern = p->as_string();
    if (auto* us = o.find_ci("updateSource"); us && us->is_object()) {
        if (auto* r = us->find_ci("repo"); r && !r->as_string().empty()) m.update_repo = r->as_string();
        if (auto* ap = us->find_ci("assetPattern"); ap && !ap->as_string().empty()) m.asset_pattern = ap->as_string();
    }
    auto read_list = [&](const char* key, std::vector<std::string>& dst) {
        if (auto* arr = o.find_ci(key); arr && arr->is_array()) {
            for (const auto& x : arr->as_array()) {
                if (x.is_string() && !x.as_string().empty()) dst.push_back(x.as_string());
            }
        }
    };
    read_list("tags", m.tags);
    read_list("permissions", m.permissions);
    read_list("capabilities", m.capabilities);
    read_list("exclusiveSlots", m.exclusive_slots);
    read_list("conflictsWith", m.conflicts_with);
    if (m.name.empty()) m.name = m.id;
    return !m.id.empty();
}

bool parse_install_meta(const fs::path& dir, PluginInstallMeta& meta) {
    std::string txt;
    if (!read_file_utf8(dir / L".install_meta.json", txt)) return false;
    auto parsed = JsonValue::parse(txt);
    if (!parsed || !parsed->is_object()) return false;
    const auto& o = *parsed;
    if (auto* p = o.find_ci("sourceRegistry")) meta.source_registry = p->as_string();
    if (auto* p = o.find_ci("updateRepo")) meta.update_repo = p->as_string();
    if (auto* p = o.find_ci("downloadUrl")) meta.download_url = p->as_string();
    if (auto* p = o.find_ci("installedSha256")) meta.installed_sha256 = p->as_string();
    if (auto* p = o.find_ci("trustLevel")) meta.trust_level = p->as_string();
    return true;
}

void write_install_meta(const fs::path& dir, const PluginInstallMeta& meta) {
    try {
        JsonValue obj = JsonValue::Object{};
        obj["sourceRegistry"] = meta.source_registry;
        obj["updateRepo"] = meta.update_repo;
        obj["downloadUrl"] = meta.download_url;
        obj["installedSha256"] = meta.installed_sha256;
        obj["trustLevel"] = meta.trust_level;
        std::ofstream ofs(dir / L".install_meta.json", std::ios::binary | std::ios::trunc);
        if (ofs) {
            std::string s = obj.dump(true, 2);
            ofs.write(s.data(), static_cast<std::streamsize>(s.size()));
            ofs.flush();
        }
    } catch (...) {}
}

bool is_safe_plugin_id(const std::string& id) {
    if (id.empty() || id.size() > 96) return false;
    for (char c : id) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    if (id.find("..") != std::string::npos) return false;
    return true;
}

bool check_manifest_compatibility(const PluginManifest& m, std::string& err_out) {
    if (!m.min_host_version.empty()) {
        if (is_newer_version(m.min_host_version, kAppVersion)) {
            err_out = "Требуется Overgrid v" + m.min_host_version + " или новее (установлена v" + std::string(kAppVersion) + ")";
            return false;
        }
    }
    if (!m.api_version.empty()) {
        SemVer av = parse_semver(m.api_version);
        if (av.valid && av.major > OVERGRID_PLUGIN_ABI_VERSION_V5) {
            err_out = "Неподдерживаемая версия ABI плагина (" + m.api_version + ")";
            return false;
        }
    }
    return true;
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
            parse_install_meta(entry.path(), rec.install_meta);
            rec.directory = entry.path().wstring();
            rec.status = PluginStatus::Disabled;

            fs::path pending_dir = fs::path(ConfigStore::pending_plugin_updates_dir()) / utf8_to_wide(rec.manifest.id);
            std::error_code pec;
            rec.pending_restart_update = fs::exists(pending_dir, pec);

            // Check if this is a legacy C#-only DLL plugin (no themeFile and no nativeDll)
            bool has_theme = !rec.manifest.theme_file.empty();
            bool has_native = !rec.manifest.native_dll.empty();
            std::string compat_err;
            if (!has_theme && !has_native) {
                rec.status = PluginStatus::Incompatible;
                rec.error_message = "Требует нативную сборку v3 (C ABI DLL)";
            } else if (!check_manifest_compatibility(rec.manifest, compat_err)) {
                rec.status = PluginStatus::Incompatible;
                rec.error_message = compat_err;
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

void PluginManager::apply_pending_updates() {
    std::error_code ec;
    fs::path pending_root(ConfigStore::pending_plugin_updates_dir());
    if (!fs::exists(pending_root, ec)) return;

    fs::path plugins_root(ConfigStore::plugins_dir());
    fs::path backup_root(ConfigStore::plugin_backup_dir());
    fs::create_directories(plugins_root, ec);

    for (const auto& entry : fs::directory_iterator(pending_root, ec)) {
        if (!entry.is_directory()) continue;
        std::wstring folder_name = entry.path().filename().wstring();
        std::string pid = wide_to_utf8(folder_name);
        if (!is_safe_plugin_id(pid)) continue;

        fs::path dest = plugins_root / folder_name;
        if (fs::exists(entry.path() / L".delete_marker", ec)) {
            fs::remove_all(dest, ec);
            fs::remove_all(entry.path(), ec);
            continue;
        }

        if (!fs::exists(entry.path() / L"plugin.json", ec)) {
            fs::remove_all(entry.path(), ec);
            continue;
        }

        // Back up previous version before applying deferred update
        if (fs::exists(dest, ec)) {
            fs::create_directories(backup_root, ec);
            fs::path bak = backup_root / folder_name;
            fs::remove_all(bak, ec);
            fs::rename(dest, bak, ec);
            if (ec) {
                ec.clear();
                fs::remove_all(dest, ec);
            }
        }

        fs::rename(entry.path(), dest, ec);
        if (ec) {
            ec.clear();
            fs::create_directories(dest, ec);
            fs::copy(entry.path(), dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (!ec) {
                fs::remove_all(entry.path(), ec);
            }
        }
    }
}

void PluginManager::discover_and_restore(const std::vector<std::string>& enabled_ids,
                                         const std::vector<std::string>& prio) {
    apply_pending_updates();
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
        api.abi_version = OVERGRID_PLUGIN_ABI_VERSION_V5;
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

        // SDK v4 extensions
        api.register_widget_v4 = &PluginManager::api_register_widget_v4;
        api.register_dock_tab_v4 = &PluginManager::api_register_dock_tab_v4;
        api.attach_tile_surface = &PluginManager::api_attach_tile_surface;
        api.update_tile_surface_rect = &PluginManager::api_update_tile_surface_rect;
        api.detach_tile_surface = &PluginManager::api_detach_tile_surface;
        api.set_pointer_capture = &PluginManager::api_set_pointer_capture;
        api.request_widget_focus = &PluginManager::api_request_widget_focus;
        api.invalidate_tile = &PluginManager::api_invalidate_tile;
        api.set_tile_fullscreen = &PluginManager::api_set_tile_fullscreen;
        api.get_host_env = &PluginManager::api_get_host_env;
        api.get_tile_snapshot = &PluginManager::api_get_tile_snapshot;
        api.get_tile_state_json = &PluginManager::api_get_tile_state_json;
        api.set_tile_state_json = &PluginManager::api_set_tile_state_json;
        api.evict_cached_image = &PluginManager::api_evict_cached_image;
        api.get_shared_gpu_context = &PluginManager::api_get_shared_gpu_context;
        api.show_context_menu = &PluginManager::api_show_context_menu;
        api.register_hotkey = &PluginManager::api_register_hotkey;

        // SDK v5 extensions
        api.register_popup_window = &PluginManager::api_register_popup_window;
        api.unregister_popup_window = &PluginManager::api_unregister_popup_window;
        api.get_popup_owner_hwnd = &PluginManager::api_get_popup_owner_hwnd;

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
    if (cb_.on_plugin_enabled) cb_.on_plugin_enabled(plugin_id);
    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
    return true;
}

void PluginManager::cleanup_plugin_registrations(const std::string& plugin_id) {
    if (cb_.on_plugin_unloading) cb_.on_plugin_unloading(plugin_id);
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
    PluginInstallMeta meta;
    meta.trust_level = "local";
    bool deferred = false;
    std::string installed_id;
    return install_or_update_package(path, meta, true, deferred, installed_id, msg_out);
}

bool PluginManager::install_or_update_package(const std::wstring& archive_or_dir,
                                              const PluginInstallMeta& meta,
                                              bool auto_enable,
                                              bool& deferred_until_restart,
                                              std::string& installed_id_out,
                                              std::string& msg_out) {
    deferred_until_restart = false;
    installed_id_out.clear();
    try {
        fs::path src(archive_or_dir);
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

        auto cleanup = [&] {
            if (cleanup_temp) {
                std::error_code ec;
                fs::remove_all(temp_dir, ec);
            }
        };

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
            cleanup();
            msg_out = "В архиве не найден файл plugin.json";
            return false;
        }

        PluginManifest m;
        if (!parse_manifest(manifest_dir / L"plugin.json", m) || !is_safe_plugin_id(m.id)) {
            cleanup();
            msg_out = "Некорректный или небезопасный plugin.json";
            return false;
        }

        std::string compat_err;
        if (!check_manifest_compatibility(m, compat_err)) {
            cleanup();
            msg_out = compat_err;
            return false;
        }

        installed_id_out = m.id;
        bool existed = false;
        bool was_active = false;
        std::string old_version;
        if (const auto* existing = find_plugin(m.id)) {
            existed = true;
            was_active = (existing->status == PluginStatus::Active);
            old_version = existing->manifest.version;
        }

        // Unload active DLL before hot-swapping files
        if (was_active) {
            disable_plugin(m.id);
        }

        fs::path dest = fs::path(ConfigStore::plugins_dir()) / utf8_to_wide(m.id);
        fs::path backup = fs::path(ConfigStore::plugin_backup_dir()) / utf8_to_wide(m.id);
        std::error_code ec;
        bool has_backup = false;

        if (fs::exists(dest, ec)) {
            fs::create_directories(backup.parent_path(), ec);
            fs::remove_all(backup, ec);
            ec.clear();
            fs::rename(dest, backup, ec);
            if (ec) {
                // DLL or child process (e.g., WebView2) still locks files in the plugin folder:
                // stage atomically into pending-plugin-updates/ for clean swap on next restart!
                fs::path pending = fs::path(ConfigStore::pending_plugin_updates_dir()) / utf8_to_wide(m.id);
                ec.clear();
                fs::remove_all(pending, ec);
                fs::create_directories(pending, ec);
                fs::copy(manifest_dir, pending, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                if (!ec) {
                    write_install_meta(pending, meta);
                    deferred_until_restart = true;
                    for (auto& rec : plugins_) {
                        if (rec.manifest.id == m.id) rec.pending_restart_update = true;
                    }
                    if (was_active) enable_plugin(m.id);
                    cleanup();
                    msg_out = "Обновление «" + m.name + "» v" + m.version + " подготовлено и применится при перезапуске";
                    if (cb_.on_ui_refresh) cb_.on_ui_refresh();
                    return true;
                }
                if (was_active) enable_plugin(m.id);
                cleanup();
                msg_out = "Не удалось подготовить обновление плагина (файлы заняты)";
                return false;
            }
            has_backup = true;
        }

        fs::create_directories(dest, ec);
        ec.clear();
        fs::copy(manifest_dir, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            fs::remove_all(dest, ec);
            if (has_backup) {
                ec.clear();
                fs::rename(backup, dest, ec);
            }
            if (was_active) enable_plugin(m.id);
            cleanup();
            msg_out = "Ошибка копирования файлов плагина";
            return false;
        }

        write_install_meta(dest, meta);
        cleanup();

        // Remove stale pending folder if any
        fs::remove_all(fs::path(ConfigStore::pending_plugin_updates_dir()) / utf8_to_wide(m.id), ec);

        std::erase_if(plugins_, [&](const PluginRecord& r) { return r.manifest.id == m.id; });
        discover_plugins();

        bool should_enable = was_active || auto_enable;
        if (should_enable) {
            std::string err;
            if (!enable_plugin(m.id, &err)) {
                // Automatic rollback to previous working backup if hot-swap update failed!
                if (has_backup) {
                    std::string rb_msg;
                    if (try_rollback_plugin(m.id, rb_msg)) {
                        if (was_active) enable_plugin(m.id);
                        msg_out = "Новая версия «" + m.name + "» не запустилась (" + err + ") — выполнен откат на v" + old_version;
                        return false;
                    }
                }
                msg_out = "Установлен, но не активирован: " + err;
                return true;
            }
        }

        if (existed && !old_version.empty() && old_version != m.version) {
            msg_out = "Плагин «" + m.name + "» обновлён: v" + old_version + " → v" + m.version;
        } else {
            msg_out = "Плагин «" + m.name + "» v" + m.version + (should_enable ? " установлен и включён" : " установлен");
        }
        return true;
    } catch (const std::exception& e) {
        msg_out = std::string("Ошибка установки: ") + e.what();
        return false;
    }
}

bool PluginManager::try_rollback_plugin(const std::string& plugin_id, std::string& msg_out) {
    if (!is_safe_plugin_id(plugin_id)) return false;
    fs::path backup = fs::path(ConfigStore::plugin_backup_dir()) / utf8_to_wide(plugin_id);
    fs::path dest = fs::path(ConfigStore::plugins_dir()) / utf8_to_wide(plugin_id);
    std::error_code ec;
    if (!fs::exists(backup / L"plugin.json", ec)) return false;

    disable_plugin(plugin_id);
    std::erase_if(plugins_, [&](const PluginRecord& r) { return r.manifest.id == plugin_id; });

    fs::remove_all(dest, ec);
    ec.clear();
    fs::rename(backup, dest, ec);
    if (ec) {
        ec.clear();
        fs::create_directories(dest, ec);
        fs::copy(backup, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) return false;
        fs::remove_all(backup, ec);
    }

    discover_plugins();
    msg_out = "Плагин восстановлен из резервной копии";
    return true;
}

bool PluginManager::uninstall_plugin(const std::string& plugin_id, bool& deferred_until_restart, std::string& msg_out) {
    deferred_until_restart = false;
    if (!is_safe_plugin_id(plugin_id)) {
        msg_out = "Некорректный ID плагина";
        return false;
    }

    std::string display_name = plugin_id;
    std::wstring dir_path;
    if (const auto* rec = find_plugin(plugin_id)) {
        display_name = rec->manifest.name.empty() ? plugin_id : rec->manifest.name;
        dir_path = rec->directory;
    }

    disable_plugin(plugin_id);
    std::erase_if(plugins_, [&](const PluginRecord& r) { return r.manifest.id == plugin_id; });
    std::erase(priority_order_, plugin_id);

    std::error_code ec;
    fs::path target = dir_path.empty()
        ? (fs::path(ConfigStore::plugins_dir()) / utf8_to_wide(plugin_id))
        : fs::path(dir_path);
    fs::remove_all(fs::path(ConfigStore::plugin_backup_dir()) / utf8_to_wide(plugin_id), ec);
    fs::remove_all(fs::path(ConfigStore::pending_plugin_updates_dir()) / utf8_to_wide(plugin_id), ec);

    ec.clear();
    if (fs::exists(target, ec)) {
        fs::remove_all(target, ec);
        if (ec || fs::exists(target)) {
            // Mark for deletion on next startup if files are still held open
            fs::path pending = fs::path(ConfigStore::pending_plugin_updates_dir()) / utf8_to_wide(plugin_id);
            ec.clear();
            fs::create_directories(pending, ec);
            std::ofstream ofs(pending / L".delete_marker", std::ios::binary | std::ios::trunc);
            ofs << "delete";
            deferred_until_restart = true;
        }
    }

    if (cb_.on_state_changed) cb_.on_state_changed();
    if (cb_.on_ui_refresh) cb_.on_ui_refresh();

    msg_out = deferred_until_restart
        ? ("Плагин «" + display_name + "» отключён и будет полностью удалён при перезапуске")
        : ("Плагин «" + display_name + "» удалён");
    return true;
}

const PluginRecord* PluginManager::find_plugin(const std::string& plugin_id) const {
    for (const auto& rec : plugins_) {
        if (rec.manifest.id == plugin_id) return &rec;
    }
    return nullptr;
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

// --- SDK v4 Lifecycle Dispatchers ---
void PluginManager::notify_tile_created(const std::string& widget_type_id, const std::string& tile_id,
                                        const OvergridTileSnapshot& snap) {
    const auto* w = find_widget(widget_type_id);
    if (!w || !w->on_tile_created) return;
    std::string pid = w->plugin_id;
    auto fn = w->on_tile_created;
    void* ud = w->user_data;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_tile_created_seh(fn, tile_id.c_str(), &snap, ud, &exc_code);
    }
    if (!ok) {
        report_runtime_fault(pid, format_runtime_seh_msg("on_tile_created", exc_code));
    }
}

void PluginManager::notify_tile_destroyed(const std::string& widget_type_id, const std::string& tile_id) {
    const auto* w = find_widget(widget_type_id);
    if (!w || !w->on_tile_destroyed) return;
    std::string pid = w->plugin_id;
    auto fn = w->on_tile_destroyed;
    void* ud = w->user_data;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_tile_destroyed_seh(fn, tile_id.c_str(), ud, &exc_code);
    }
    if (!ok) {
        report_runtime_fault(pid, format_runtime_seh_msg("on_tile_destroyed", exc_code));
    }
}

void PluginManager::notify_tile_visibility_changed(const std::string& widget_type_id, const std::string& tile_id,
                                                   OvergridTileVisibility vis, int hud_opacity, int is_click_through) {
    const auto* w = find_widget(widget_type_id);
    if (!w || !w->on_tile_visibility_changed) return;
    std::string pid = w->plugin_id;
    auto fn = w->on_tile_visibility_changed;
    void* ud = w->user_data;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(pid.c_str());
        ok = call_tile_vis_seh(fn, tile_id.c_str(), vis, hud_opacity, is_click_through, ud, &exc_code);
    }
    if (!ok) {
        report_runtime_fault(pid, format_runtime_seh_msg("on_tile_visibility_changed", exc_code));
    }
}

void PluginManager::invoke_menu_select_safe(const std::string& plugin_id, OvergridMenuSelectFn fn,
                                            int item_id, void* user_data) {
    if (!fn) return;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(plugin_id.c_str());
        ok = call_menu_select_seh(fn, item_id, user_data, &exc_code);
    }
    if (!ok) {
        report_runtime_fault(plugin_id, format_runtime_seh_msg("контекстном меню плагина", exc_code));
    }
}

void PluginManager::invoke_hotkey_safe(const std::string& plugin_id, OvergridSimpleActionFn fn, void* user_data) {
    if (!fn) return;
    DWORD exc_code = 0;
    bool ok = true;
    {
        crash_guard::PluginCallScope scope(plugin_id.c_str());
        ok = call_hotkey_trigger_seh(fn, user_data, &exc_code);
    }
    if (!ok) {
        report_runtime_fault(plugin_id, format_runtime_seh_msg("горячей клавише плагина", exc_code));
    }
}

// --- SDK v4 C ABI Trampolines ---
void PluginManager::api_register_widget_v4(void* host, const char* pid, const OvergridWidgetDescV4* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !desc) return;
    if (desc->struct_size < offsetof(OvergridWidgetDescV4, base) + sizeof(OvergridWidgetDesc)) return;
    if (!desc->base.type_id) return;

    RegisteredPluginWidget w;
    w.plugin_id = pid;
    w.full_type_id = std::string(pid) + ":" + desc->base.type_id;
    w.display_name = desc->base.display_name ? desc->base.display_name : desc->base.type_id;
    w.icon_utf8 = desc->base.icon_utf8 ? desc->base.icon_utf8 : "🧩";
    w.default_width = desc->base.default_width > 60 ? desc->base.default_width : 280.0;
    w.default_height = desc->base.default_height > 60 ? desc->base.default_height : 180.0;
    w.refresh_interval_ms = desc->base.refresh_interval_ms;
    w.on_render = desc->base.on_render;
    w.on_click = desc->base.on_click;
    w.user_data = desc->base.user_data;

    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_pointer_event) + sizeof(desc->on_pointer_event))
        w.on_pointer_event = desc->on_pointer_event;
    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_wheel) + sizeof(desc->on_wheel))
        w.on_wheel = desc->on_wheel;
    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_key_event) + sizeof(desc->on_key_event))
        w.on_key_event = desc->on_key_event;
    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_focus_changed) + sizeof(desc->on_focus_changed))
        w.on_focus_changed = desc->on_focus_changed;
    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_tile_created) + sizeof(desc->on_tile_created))
        w.on_tile_created = desc->on_tile_created;
    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_tile_destroyed) + sizeof(desc->on_tile_destroyed))
        w.on_tile_destroyed = desc->on_tile_destroyed;
    if (desc->struct_size >= offsetof(OvergridWidgetDescV4, on_tile_visibility_changed) + sizeof(desc->on_tile_visibility_changed))
        w.on_tile_visibility_changed = desc->on_tile_visibility_changed;

    self->widgets_.push_back(std::move(w));
}

void PluginManager::api_register_dock_tab_v4(void* host, const char* pid, const OvergridDockTabDescV4* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !desc) return;
    if (desc->struct_size < offsetof(OvergridDockTabDescV4, base) + sizeof(OvergridDockTabDesc)) return;
    if (!desc->base.id || !desc->base.on_render_drawer) return;

    RegisteredDockTab tab;
    tab.plugin_id = pid;
    tab.full_id = std::string(pid) + ":" + desc->base.id;
    tab.tooltip = desc->base.tooltip_utf8 ? desc->base.tooltip_utf8 : desc->base.id;
    tab.drawer_width = std::clamp(desc->base.drawer_width > 100.0f ? desc->base.drawer_width : 580.0f, 320.0f, 820.0f);
    tab.drawer_height = std::clamp(desc->base.drawer_height > 80.0f ? desc->base.drawer_height : 220.0f, 120.0f, 540.0f);
    tab.on_render_icon = desc->base.on_render_icon;
    tab.on_render_drawer = desc->base.on_render_drawer;
    tab.on_click_drawer = desc->base.on_click_drawer;
    tab.user_data = desc->base.user_data;

    if (desc->struct_size >= offsetof(OvergridDockTabDescV4, on_pointer_event) + sizeof(desc->on_pointer_event))
        tab.on_pointer_event = desc->on_pointer_event;
    if (desc->struct_size >= offsetof(OvergridDockTabDescV4, on_wheel) + sizeof(desc->on_wheel))
        tab.on_wheel = desc->on_wheel;
    if (desc->struct_size >= offsetof(OvergridDockTabDescV4, on_key_event) + sizeof(desc->on_key_event))
        tab.on_key_event = desc->on_key_event;

    self->dock_tabs_.push_back(std::move(tab));
}

uint64_t PluginManager::api_attach_tile_surface(void* host, const char* pid, const char* tile_id, const OvergridSurfaceDesc* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !tile_id || !desc || !self->cb_.on_attach_tile_surface) return 0;
    if (desc->struct_size < sizeof(OvergridSurfaceDesc)) return 0;
    return self->cb_.on_attach_tile_surface(pid, tile_id, *desc);
}

void PluginManager::api_update_tile_surface_rect(void* host, uint64_t surface_id, float lx, float ly, float lw, float lh, float r, int visible) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || surface_id == 0 || !self->cb_.on_update_tile_surface_rect) return;
    self->cb_.on_update_tile_surface_rect(surface_id, lx, ly, lw, lh, r, visible != 0);
}

void PluginManager::api_detach_tile_surface(void* host, uint64_t surface_id) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || surface_id == 0 || !self->cb_.on_detach_tile_surface) return;
    self->cb_.on_detach_tile_surface(surface_id);
}

void PluginManager::api_set_pointer_capture(void* host, const char* tile_id, int capture) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !tile_id || !self->cb_.on_set_pointer_capture) return;
    self->cb_.on_set_pointer_capture(tile_id, capture != 0);
}

void PluginManager::api_request_widget_focus(void* host, const char* tile_id, int focus) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !tile_id || !self->cb_.on_request_widget_focus) return;
    self->cb_.on_request_widget_focus(tile_id, focus != 0);
}

void PluginManager::api_invalidate_tile(void* host, const char* tile_id) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !tile_id || !self->cb_.on_invalidate_tile) return;
    self->cb_.on_invalidate_tile(tile_id);
}

void PluginManager::api_set_tile_fullscreen(void* host, const char* tile_id, int fullscreen) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !tile_id || !self->cb_.on_set_tile_fullscreen) return;
    self->cb_.on_set_tile_fullscreen(tile_id, fullscreen != 0);
}

int PluginManager::api_get_host_env(void* host, OvergridHostEnvV4* out_env) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !out_env || !self->cb_.on_get_host_env) return 0;
    if (out_env->struct_size != 0 && out_env->struct_size < sizeof(OvergridHostEnvV4)) return 0;
    out_env->struct_size = sizeof(OvergridHostEnvV4);
    return self->cb_.on_get_host_env(*out_env) ? 1 : 0;
}

int PluginManager::api_get_tile_snapshot(void* host, const char* tile_id, OvergridTileSnapshot* out_snap) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !tile_id || !out_snap || !self->cb_.on_get_tile_snapshot) return 0;
    return self->cb_.on_get_tile_snapshot(tile_id, *out_snap) ? 1 : 0;
}

size_t PluginManager::api_get_tile_state_json(void* host, const char* pid, const char* tile_id, char* out_buf, size_t buf_size) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !tile_id || !self->cb_.on_get_tile_state_json) return 0;
    return self->cb_.on_get_tile_state_json(pid, tile_id, out_buf, buf_size);
}

void PluginManager::api_set_tile_state_json(void* host, const char* pid, const char* tile_id, const char* json_utf8) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !tile_id || !self->cb_.on_set_tile_state_json) return;
    self->cb_.on_set_tile_state_json(pid, tile_id, json_utf8 ? json_utf8 : "");
}

void PluginManager::api_evict_cached_image(void* host, uint64_t cache_key) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || cache_key == 0 || !self->cb_.on_evict_cached_image) return;
    self->cb_.on_evict_cached_image(cache_key);
}

int PluginManager::api_get_shared_gpu_context(void* host, OvergridGpuContextV4* out_gpu) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !out_gpu || !self->cb_.on_get_shared_gpu_context) return 0;
    if (out_gpu->struct_size != 0 && out_gpu->struct_size < sizeof(OvergridGpuContextV4)) return 0;
    out_gpu->struct_size = sizeof(OvergridGpuContextV4);
    return self->cb_.on_get_shared_gpu_context(*out_gpu) ? 1 : 0;
}

void PluginManager::api_show_context_menu(void* host, const char* pid, const char* tile_id, float lx, float ly,
                                          const OvergridMenuItemV4* items, int count,
                                          OvergridMenuSelectFn on_select, void* user_data) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !items || count <= 0 || !self->cb_.on_show_context_menu) return;
    std::vector<PluginMenuItem> copy;
    copy.reserve(static_cast<size_t>(std::min(count, 64)));
    for (int i = 0; i < count && i < 64; ++i) {
        PluginMenuItem m;
        m.id = items[i].id;
        m.label = items[i].label_utf8 ? items[i].label_utf8 : "";
        m.icon = items[i].icon_utf8 ? items[i].icon_utf8 : "";
        m.is_checked = items[i].is_checked != 0;
        m.is_disabled = items[i].is_disabled != 0;
        m.is_separator = items[i].is_separator != 0;
        copy.push_back(std::move(m));
    }
    self->cb_.on_show_context_menu(pid, tile_id ? tile_id : "", lx, ly, std::move(copy), on_select, user_data);
}

int PluginManager::api_register_hotkey(void* host, const char* pid, const OvergridHotkeyDescV4* desc) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !desc || !desc->id || !desc->on_trigger || !self->cb_.on_register_hotkey) return 0;
    return self->cb_.on_register_hotkey(pid, *desc) ? 1 : 0;
}

// --- SDK v5 C ABI Trampolines ---
int PluginManager::api_register_popup_window(void* host, const char* pid, void* popup_hwnd) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !popup_hwnd || !self->cb_.on_register_popup_window) return 0;
    return self->cb_.on_register_popup_window(pid, static_cast<HWND>(popup_hwnd)) ? 1 : 0;
}

void PluginManager::api_unregister_popup_window(void* host, const char* pid, void* popup_hwnd) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !pid || !self->cb_.on_unregister_popup_window) return;
    self->cb_.on_unregister_popup_window(pid, static_cast<HWND>(popup_hwnd));
}

void* PluginManager::api_get_popup_owner_hwnd(void* host) {
    auto* self = static_cast<PluginManager*>(host);
    if (!self || !self->cb_.on_get_popup_owner_hwnd) return nullptr;
    return static_cast<void*>(self->cb_.on_get_popup_owner_hwnd());
}

} // namespace overgrid
