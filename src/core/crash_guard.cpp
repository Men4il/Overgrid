#include "core/crash_guard.hpp"
#include "core/config_store.hpp"
#include "core/json.hpp"
#include "core/types.hpp"
#include <psapi.h>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace overgrid::crash_guard {

namespace {

constexpr size_t kMaxTrackedPlugins = 64;

struct TrackedPluginSlot {
    std::atomic<uint32_t> state{ 0 }; // 0 = empty, 1 = writing, 2 = active
    char plugin_id[128]{};
    char plugin_name[128]{};
    wchar_t plugin_dir_lower[MAX_PATH]{};
    size_t plugin_dir_len = 0;
    HMODULE module_handle = nullptr;
    uintptr_t base_addr = 0;
    uintptr_t end_addr = 0;
};

TrackedPluginSlot g_slots[kMaxTrackedPlugins];

wchar_t g_crash_report_path[MAX_PATH]{};
wchar_t g_last_crash_path[MAX_PATH]{};
wchar_t g_session_state_path[MAX_PATH]{};
HMODULE g_host_module = nullptr;
bool g_initialized = false;

std::atomic_flag g_handling_crash = ATOMIC_FLAG_INIT;

// Breadcrumb state for uncatchable crashes during load/unload
std::atomic<uint32_t> g_breadcrumb_seq{ 0 };
char g_loading_id[128]{};
char g_loading_name[128]{};
char g_unloading_id[128]{};
char g_unloading_name[128]{};

thread_local const char* t_active_plugin_id = nullptr;
thread_local const char* t_active_plugin_name = nullptr;

void copy_cstr(char* dst, size_t dst_cap, const char* src) noexcept {
    if (!dst || dst_cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; i + 1 < dst_cap && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

void copy_wstr_lower(wchar_t* dst, size_t dst_cap, const std::wstring& src, size_t& out_len) noexcept {
    out_len = 0;
    if (!dst || dst_cap == 0) return;
    size_t i = 0;
    for (; i + 1 < dst_cap && i < src.size(); ++i) {
        wchar_t c = src[i];
        if (c == L'/') c = L'\\';
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        dst[i] = c;
    }
    // Ensure trailing backslash for clean prefix matching
    if (i > 0 && dst[i - 1] != L'\\' && i + 1 < dst_cap) {
        dst[i++] = L'\\';
    }
    dst[i] = L'\0';
    out_len = i;
}

// Appends JSON-escaped UTF-8 string into fixed buffer without heap allocation.
size_t append_json_escaped(char* dst, size_t cap, size_t pos, const char* src) noexcept {
    if (!src || pos >= cap) return pos;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(src); *p && pos + 2 < cap; ++p) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            if (pos + 2 >= cap) break;
            dst[pos++] = '\\';
            dst[pos++] = static_cast<char>(c);
        } else if (c == '\n') {
            if (pos + 2 >= cap) break;
            dst[pos++] = '\\';
            dst[pos++] = 'n';
        } else if (c == '\r') {
            if (pos + 2 >= cap) break;
            dst[pos++] = '\\';
            dst[pos++] = 'r';
        } else if (c == '\t') {
            if (pos + 2 >= cap) break;
            dst[pos++] = '\\';
            dst[pos++] = 't';
        } else if (c < 0x20) {
            if (pos + 6 >= cap) break;
            int n = std::snprintf(dst + pos, cap - pos, "\\u%04x", static_cast<unsigned int>(c));
            if (n > 0) pos += static_cast<size_t>(n);
        } else {
            dst[pos++] = static_cast<char>(c);
        }
    }
    if (pos < cap) dst[pos] = '\0';
    return pos;
}

size_t append_raw(char* dst, size_t cap, size_t pos, const char* lit) noexcept {
    if (!lit || pos >= cap) return pos;
    while (*lit && pos + 1 < cap) {
        dst[pos++] = *lit++;
    }
    if (pos < cap) dst[pos] = '\0';
    return pos;
}

bool write_raw_file_flushed(const wchar_t* path, const char* data, size_t len) noexcept {
    if (!path || path[0] == L'\0') return false;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data, static_cast<DWORD>(len), &written, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);
    return ok != FALSE && written == len;
}

void write_session_state_file(bool active, const char* loading_id, const char* loading_name,
                              const char* unloading_id, const char* unloading_name) noexcept {
    if (!g_initialized) return;
    char buf[1024]{};
    size_t pos = 0;
    pos = append_raw(buf, sizeof(buf), pos, "{\"sessionActive\":");
    pos = append_raw(buf, sizeof(buf), pos, active ? "true" : "false");
    pos = append_raw(buf, sizeof(buf), pos, ",\"loadingPluginId\":\"");
    pos = append_json_escaped(buf, sizeof(buf), pos, loading_id ? loading_id : "");
    pos = append_raw(buf, sizeof(buf), pos, "\",\"loadingPluginName\":\"");
    pos = append_json_escaped(buf, sizeof(buf), pos, loading_name ? loading_name : "");
    pos = append_raw(buf, sizeof(buf), pos, "\",\"unloadingPluginId\":\"");
    pos = append_json_escaped(buf, sizeof(buf), pos, unloading_id ? unloading_id : "");
    pos = append_raw(buf, sizeof(buf), pos, "\",\"unloadingPluginName\":\"");
    pos = append_json_escaped(buf, sizeof(buf), pos, unloading_name ? unloading_name : "");
    pos = append_raw(buf, sizeof(buf), pos, "\"}\n");
    write_raw_file_flushed(g_session_state_path, buf, pos);
}

const char* exception_code_name(DWORD code) noexcept {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:         return "Access Violation";
        case EXCEPTION_IN_PAGE_ERROR:            return "In-Page Error";
        case EXCEPTION_STACK_OVERFLOW:           return "Stack Overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return "Illegal Instruction";
        case EXCEPTION_PRIV_INSTRUCTION:         return "Privileged Instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "Integer Divide by Zero";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "Float Divide by Zero";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "Array Bounds Exceeded";
        case STATUS_HEAP_CORRUPTION:             return "Heap Corruption";
        case 0xC0000409u:                        return "Stack Buffer Overrun";
        case 0xE06D7363u:                        return "Unhandled C++ Exception";
        case 0x40000015u:                        return "Fatal App Exit / Abort";
        default:                                 return "Unhandled Exception";
    }
}

void format_timestamp_utc(char* dst, size_t cap) noexcept {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::snprintf(dst, cap, "%04u-%02u-%02u %02u:%02u:%02u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

void wide_filename_to_utf8_buf(const wchar_t* full_path, char* out, size_t out_cap) noexcept {
    if (!full_path || !out || out_cap == 0) return;
    const wchar_t* fname = full_path;
    for (const wchar_t* p = full_path; *p; ++p) {
        if (*p == L'\\' || *p == L'/') fname = p + 1;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, fname, -1, out, static_cast<int>(out_cap), nullptr, nullptr);
    if (n <= 0) copy_cstr(out, out_cap, "unknown");
}

bool match_address_to_plugin(uintptr_t addr, char* out_id, size_t id_cap,
                             char* out_name, size_t name_cap) noexcept {
    if (addr == 0) return false;

    // 1. Direct address-range check against registered plugin DLLs (zero Win32 calls, fastest & safest)
    for (size_t i = 0; i < kMaxTrackedPlugins; ++i) {
        if (g_slots[i].state.load(std::memory_order_acquire) != 2) continue;
        if (g_slots[i].base_addr != 0 && addr >= g_slots[i].base_addr && addr < g_slots[i].end_addr) {
            copy_cstr(out_id, id_cap, g_slots[i].plugin_id);
            copy_cstr(out_name, name_cap, g_slots[i].plugin_name);
            return true;
        }
    }

    // 2. Check if the address belongs to a helper DLL located inside a plugin's directory
    //    (never attribute the host executable itself to a plugin via directory prefix!)
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr), &mod) && mod && mod != g_host_module) {
        wchar_t mod_path[MAX_PATH]{};
        DWORD len = GetModuleFileNameW(mod, mod_path, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            for (DWORD k = 0; k < len; ++k) {
                if (mod_path[k] == L'/') mod_path[k] = L'\\';
                if (mod_path[k] >= L'A' && mod_path[k] <= L'Z') {
                    mod_path[k] = static_cast<wchar_t>(mod_path[k] - L'A' + L'a');
                }
            }
            for (size_t i = 0; i < kMaxTrackedPlugins; ++i) {
                if (g_slots[i].state.load(std::memory_order_acquire) != 2) continue;
                size_t dlen = g_slots[i].plugin_dir_len;
                if (dlen > 0 && len >= dlen && _wcsnicmp(mod_path, g_slots[i].plugin_dir_lower, dlen) == 0) {
                    copy_cstr(out_id, id_cap, g_slots[i].plugin_id);
                    copy_cstr(out_name, name_cap, g_slots[i].plugin_name);
                    return true;
                }
            }
        }
    }
    return false;
}

#if defined(_M_X64) || defined(__x86_64__)
bool walk_x64_context_for_plugin(const CONTEXT* src_ctx, char* out_id, size_t id_cap,
                                 char* out_name, size_t name_cap) noexcept {
    if (!src_ctx) return false;
    CONTEXT ctx = *src_ctx;
    for (int frame = 0; frame < 32; ++frame) {
        DWORD64 rip = ctx.Rip;
        if (rip == 0) break;
        if (match_address_to_plugin(static_cast<uintptr_t>(rip), out_id, id_cap, out_name, name_cap)) {
            return true;
        }
        DWORD64 image_base = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(rip, &image_base, nullptr);
        if (!rf) {
            // Leaf function: return address is at [Rsp]
            if (ctx.Rsp == 0 || (ctx.Rsp & 7) != 0) break;
            DWORD64 ret_addr = 0;
            SIZE_T read = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(ctx.Rsp),
                                   &ret_addr, sizeof(ret_addr), &read) || read != sizeof(ret_addr)) {
                break;
            }
            ctx.Rip = ret_addr;
            ctx.Rsp += 8;
        } else {
            PVOID handler_data = nullptr;
            DWORD64 establisher_frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, rip, rf, &ctx,
                             &handler_data, &establisher_frame, nullptr);
        }
        if (ctx.Rip == rip) break;
    }
    return false;
}
#endif

void write_crash_report_raw(DWORD exc_code, uintptr_t exc_addr, bool caused_by_plugin,
                            const char* plugin_id, const char* plugin_name,
                            const char* reason_override) noexcept {
    if (!g_initialized) return;

    char ts[32]{};
    format_timestamp_utc(ts, sizeof(ts));

    char code_hex[24]{};
    std::snprintf(code_hex, sizeof(code_hex), "0x%08lX", static_cast<unsigned long>(exc_code));
    const char* exc_name = exception_code_name(exc_code);

    char mod_loc[192]{};
    if (exc_addr != 0) {
        HMODULE fault_mod = nullptr;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(exc_addr), &fault_mod) && fault_mod) {
            wchar_t mod_path[MAX_PATH]{};
            char mod_name[128]{};
            if (GetModuleFileNameW(fault_mod, mod_path, MAX_PATH) > 0) {
                wide_filename_to_utf8_buf(mod_path, mod_name, sizeof(mod_name));
            } else {
                copy_cstr(mod_name, sizeof(mod_name), "module");
            }
            uintptr_t rva = exc_addr - reinterpret_cast<uintptr_t>(fault_mod);
            std::snprintf(mod_loc, sizeof(mod_loc), "%s+0x%llX",
                          mod_name, static_cast<unsigned long long>(rva));
        } else {
            std::snprintf(mod_loc, sizeof(mod_loc), "0x%llX", static_cast<unsigned long long>(exc_addr));
        }
    }

    char reason[384]{};
    if (reason_override && reason_override[0] != '\0') {
        copy_cstr(reason, sizeof(reason), reason_override);
    } else if (mod_loc[0] != '\0') {
        std::snprintf(reason, sizeof(reason), "%s (%s) @ %s", exc_name, code_hex, mod_loc);
    } else {
        std::snprintf(reason, sizeof(reason), "%s (%s)", exc_name, code_hex);
    }

    char buf[2048]{};
    size_t pos = 0;
    pos = append_raw(buf, sizeof(buf), pos, "{\n  \"timestamp\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, ts);
    pos = append_raw(buf, sizeof(buf), pos, "\",\n  \"exceptionCode\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, code_hex);
    pos = append_raw(buf, sizeof(buf), pos, "\",\n  \"exceptionName\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, exc_name);
    pos = append_raw(buf, sizeof(buf), pos, "\",\n  \"location\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, mod_loc);
    pos = append_raw(buf, sizeof(buf), pos, "\",\n  \"causedByPlugin\": ");
    pos = append_raw(buf, sizeof(buf), pos, caused_by_plugin ? "true" : "false");
    pos = append_raw(buf, sizeof(buf), pos, ",\n  \"pluginId\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, (caused_by_plugin && plugin_id) ? plugin_id : "");
    pos = append_raw(buf, sizeof(buf), pos, "\",\n  \"pluginName\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, (caused_by_plugin && plugin_name) ? plugin_name : "");
    pos = append_raw(buf, sizeof(buf), pos, "\",\n  \"reason\": \"");
    pos = append_json_escaped(buf, sizeof(buf), pos, reason);
    pos = append_raw(buf, sizeof(buf), pos, "\"\n}\n");

    write_raw_file_flushed(g_crash_report_path, buf, pos);
}

void attribute_from_current_stack_or_scope(DWORD exc_code, const char* reason_override) noexcept {
    if (g_handling_crash.test_and_set(std::memory_order_acq_rel)) return;

    char pid[128]{};
    char pname[128]{};
    bool by_plugin = false;

    void* frames[32]{};
    USHORT count = CaptureStackBackTrace(0, 32, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) {
        if (match_address_to_plugin(reinterpret_cast<uintptr_t>(frames[i]), pid, sizeof(pid), pname, sizeof(pname))) {
            by_plugin = true;
            break;
        }
    }

    if (!by_plugin && t_active_plugin_id && t_active_plugin_id[0] != '\0') {
        by_plugin = true;
        copy_cstr(pid, sizeof(pid), t_active_plugin_id);
        copy_cstr(pname, sizeof(pname), t_active_plugin_name ? t_active_plugin_name : t_active_plugin_id);
    }
    if (!by_plugin && g_loading_id[0] != '\0') {
        by_plugin = true;
        copy_cstr(pid, sizeof(pid), g_loading_id);
        copy_cstr(pname, sizeof(pname), g_loading_name[0] ? g_loading_name : g_loading_id);
    }

    uintptr_t addr = count > 0 ? reinterpret_cast<uintptr_t>(frames[0]) : 0;
    write_crash_report_raw(exc_code, addr, by_plugin, pid, pname, reason_override);
}

void on_terminate() noexcept {
    attribute_from_current_stack_or_scope(0xE06D7363u, "std::terminate (необработанное исключение C++)");
    std::_Exit(3);
}

void on_sigabrt(int) noexcept {
    attribute_from_current_stack_or_scope(0x40000015u, "SIGABRT (аварийное завершение abort)");
}

bool read_file_text(const wchar_t* path, std::string& out) {
    try {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) return false;
        std::ostringstream ss;
        ss << ifs.rdbuf();
        out = ss.str();
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

PluginCallScope::PluginCallScope(const char* plugin_id, const char* plugin_name) noexcept
    : prev_id_(t_active_plugin_id), prev_name_(t_active_plugin_name) {
    t_active_plugin_id = plugin_id;
    t_active_plugin_name = plugin_name ? plugin_name : plugin_id;
}

PluginCallScope::~PluginCallScope() noexcept {
    t_active_plugin_id = prev_id_;
    t_active_plugin_name = prev_name_;
}

void initialize() {
    if (g_initialized) return;

    std::wstring dir = ConfigStore::app_data_dir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    std::wstring crash_p = (fs::path(dir) / L"crash_report.json").wstring();
    std::wstring last_p  = (fs::path(dir) / L"last_crash.json").wstring();
    std::wstring sess_p  = (fs::path(dir) / L"session_state.json").wstring();

    wcsncpy_s(g_crash_report_path, crash_p.c_str(), _TRUNCATE);
    wcsncpy_s(g_last_crash_path, last_p.c_str(), _TRUNCATE);
    wcsncpy_s(g_session_state_path, sess_p.c_str(), _TRUNCATE);
    g_host_module = GetModuleHandleW(nullptr);

    // Reserve extra stack pages so our exception filter can still write crash_report.json on Stack Overflow
    ULONG stack_guarantee = 32768;
    SetThreadStackGuarantee(&stack_guarantee);

    std::set_terminate(&on_terminate);
    std::signal(SIGABRT, &on_sigabrt);

    g_initialized = true;
}

PreviousCrashInfo inspect_previous_session_and_start() {
    PreviousCrashInfo info;
    if (!g_initialized) initialize();

    // 1. Check explicit crash_report.json written by crash_guard_filter / terminate / abort
    std::string raw_crash;
    if (fs::exists(g_crash_report_path) && read_file_text(g_crash_report_path, raw_crash)) {
        if (auto parsed = JsonValue::parse(raw_crash); parsed && parsed->is_object()) {
            info.detected = true;
            if (auto* p = parsed->find_ci("causedByPlugin")) info.caused_by_plugin = p->as_bool(false);
            if (auto* p = parsed->find_ci("pluginId")) info.plugin_id = p->as_string();
            if (auto* p = parsed->find_ci("pluginName")) info.plugin_name = p->as_string();
            if (auto* p = parsed->find_ci("reason")) info.reason = p->as_string();
            if (auto* p = parsed->find_ci("timestamp")) info.timestamp = p->as_string();
            if (info.plugin_id.empty()) info.caused_by_plugin = false;
            if (info.plugin_name.empty()) info.plugin_name = info.plugin_id;
        }
        // Archive to last_crash.json so it isn't processed twice
        MoveFileExW(g_crash_report_path, g_last_crash_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }

    // 2. If no explicit crash report was written (e.g., __fastfail / Heap Corruption in DllMain),
    //    check session_state.json breadcrumb for an interrupted plugin load/unload!
    if (!info.detected) {
        std::string raw_sess;
        if (fs::exists(g_session_state_path) && read_file_text(g_session_state_path, raw_sess)) {
            if (auto parsed = JsonValue::parse(raw_sess); parsed && parsed->is_object()) {
                bool was_active = false;
                if (auto* p = parsed->find_ci("sessionActive")) was_active = p->as_bool(false);
                if (was_active) {
                    std::string load_id, load_name, unload_id, unload_name;
                    if (auto* p = parsed->find_ci("loadingPluginId")) load_id = p->as_string();
                    if (auto* p = parsed->find_ci("loadingPluginName")) load_name = p->as_string();
                    if (auto* p = parsed->find_ci("unloadingPluginId")) unload_id = p->as_string();
                    if (auto* p = parsed->find_ci("unloadingPluginName")) unload_name = p->as_string();

                    if (!load_id.empty()) {
                        info.detected = true;
                        info.caused_by_plugin = true;
                        info.plugin_id = load_id;
                        info.plugin_name = load_name.empty() ? load_id : load_name;
                        info.reason = "Критический вылет при загрузке/инициализации плагина";
                    } else if (!unload_id.empty()) {
                        info.detected = true;
                        info.caused_by_plugin = true;
                        info.plugin_id = unload_id;
                        info.plugin_name = unload_name.empty() ? unload_id : unload_name;
                        info.reason = "Критический вылет при выгрузке плагина";
                    }
                }
            }
        }
    }

    // Mark new session active with clean breadcrumbs
    g_loading_id[0] = '\0';
    g_loading_name[0] = '\0';
    g_unloading_id[0] = '\0';
    g_unloading_name[0] = '\0';
    write_session_state_file(true, "", "", "", "");
    return info;
}

void mark_session_clean_exit() {
    g_loading_id[0] = '\0';
    g_loading_name[0] = '\0';
    g_unloading_id[0] = '\0';
    g_unloading_name[0] = '\0';
    write_session_state_file(false, "", "", "", "");
}

void begin_plugin_load(const std::string& plugin_id, const std::string& plugin_name) {
    g_breadcrumb_seq.fetch_add(1, std::memory_order_acq_rel);
    copy_cstr(g_loading_id, sizeof(g_loading_id), plugin_id.c_str());
    copy_cstr(g_loading_name, sizeof(g_loading_name), plugin_name.empty() ? plugin_id.c_str() : plugin_name.c_str());
    g_breadcrumb_seq.fetch_add(1, std::memory_order_release);
    write_session_state_file(true, g_loading_id, g_loading_name, g_unloading_id, g_unloading_name);
}

void end_plugin_load() {
    g_breadcrumb_seq.fetch_add(1, std::memory_order_acq_rel);
    g_loading_id[0] = '\0';
    g_loading_name[0] = '\0';
    g_breadcrumb_seq.fetch_add(1, std::memory_order_release);
    write_session_state_file(true, "", "", g_unloading_id, g_unloading_name);
}

void begin_plugin_unload(const std::string& plugin_id, const std::string& plugin_name) {
    g_breadcrumb_seq.fetch_add(1, std::memory_order_acq_rel);
    copy_cstr(g_unloading_id, sizeof(g_unloading_id), plugin_id.c_str());
    copy_cstr(g_unloading_name, sizeof(g_unloading_name), plugin_name.empty() ? plugin_id.c_str() : plugin_name.c_str());
    g_breadcrumb_seq.fetch_add(1, std::memory_order_release);
    write_session_state_file(true, g_loading_id, g_loading_name, g_unloading_id, g_unloading_name);
}

void end_plugin_unload() {
    g_breadcrumb_seq.fetch_add(1, std::memory_order_acq_rel);
    g_unloading_id[0] = '\0';
    g_unloading_name[0] = '\0';
    g_breadcrumb_seq.fetch_add(1, std::memory_order_release);
    write_session_state_file(true, g_loading_id, g_loading_name, "", "");
}

void register_plugin_module(const std::string& plugin_id, const std::string& plugin_name,
                            HMODULE module_handle, const std::wstring& plugin_dir) {
    unregister_plugin_module(plugin_id);

    MODULEINFO mi{};
    uintptr_t base = 0;
    uintptr_t end = 0;
    if (module_handle && GetModuleInformation(GetCurrentProcess(), module_handle, &mi, sizeof(mi))) {
        base = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
        end = base + static_cast<uintptr_t>(mi.SizeOfImage);
    }

    for (size_t i = 0; i < kMaxTrackedPlugins; ++i) {
        uint32_t expected = 0;
        if (g_slots[i].state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
            copy_cstr(g_slots[i].plugin_id, sizeof(g_slots[i].plugin_id), plugin_id.c_str());
            copy_cstr(g_slots[i].plugin_name, sizeof(g_slots[i].plugin_name),
                      plugin_name.empty() ? plugin_id.c_str() : plugin_name.c_str());
            copy_wstr_lower(g_slots[i].plugin_dir_lower, MAX_PATH, plugin_dir, g_slots[i].plugin_dir_len);
            g_slots[i].module_handle = module_handle;
            g_slots[i].base_addr = base;
            g_slots[i].end_addr = end;
            g_slots[i].state.store(2, std::memory_order_release);
            return;
        }
    }
}

void unregister_plugin_module(const std::string& plugin_id) {
    for (size_t i = 0; i < kMaxTrackedPlugins; ++i) {
        if (g_slots[i].state.load(std::memory_order_acquire) == 2 &&
            std::strcmp(g_slots[i].plugin_id, plugin_id.c_str()) == 0) {
            g_slots[i].state.store(1, std::memory_order_acq_rel);
            g_slots[i].plugin_id[0] = '\0';
            g_slots[i].plugin_name[0] = '\0';
            g_slots[i].plugin_dir_lower[0] = L'\0';
            g_slots[i].plugin_dir_len = 0;
            g_slots[i].module_handle = nullptr;
            g_slots[i].base_addr = 0;
            g_slots[i].end_addr = 0;
            g_slots[i].state.store(0, std::memory_order_release);
        }
    }
}

void handle_unhandled_exception(EXCEPTION_POINTERS* ep) {
    if (g_handling_crash.test_and_set(std::memory_order_acq_rel)) return;

    DWORD exc_code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    uintptr_t exc_addr = (ep && ep->ExceptionRecord)
        ? reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress)
        : 0;

    char pid[128]{};
    char pname[128]{};
    bool by_plugin = false;

    // 1. Direct exception address match against loaded plugin DLLs & plugin directories
    if (exc_addr != 0 && match_address_to_plugin(exc_addr, pid, sizeof(pid), pname, sizeof(pname))) {
        by_plugin = true;
    }

    // 2. Unwind crashing thread's call stack from ContextRecord to catch crashes in CRT/Win32/D2D called by a plugin
#if defined(_M_X64) || defined(__x86_64__)
    if (!by_plugin && ep && ep->ContextRecord) {
        if (walk_x64_context_for_plugin(ep->ContextRecord, pid, sizeof(pid), pname, sizeof(pname))) {
            by_plugin = true;
        }
    }
#endif

    // 3. Thread-local active plugin callback scope
    if (!by_plugin && t_active_plugin_id && t_active_plugin_id[0] != '\0') {
        by_plugin = true;
        copy_cstr(pid, sizeof(pid), t_active_plugin_id);
        copy_cstr(pname, sizeof(pname), (t_active_plugin_name && t_active_plugin_name[0]) ? t_active_plugin_name : t_active_plugin_id);
    }

    // 4. Currently loading or unloading plugin breadcrumb
    if (!by_plugin && g_loading_id[0] != '\0') {
        by_plugin = true;
        copy_cstr(pid, sizeof(pid), g_loading_id);
        copy_cstr(pname, sizeof(pname), g_loading_name[0] ? g_loading_name : g_loading_id);
    }
    if (!by_plugin && g_unloading_id[0] != '\0') {
        by_plugin = true;
        copy_cstr(pid, sizeof(pid), g_unloading_id);
        copy_cstr(pname, sizeof(pname), g_unloading_name[0] ? g_unloading_name : g_unloading_id);
    }

    write_crash_report_raw(exc_code, exc_addr, by_plugin, pid, pname, nullptr);
}

} // namespace overgrid::crash_guard
