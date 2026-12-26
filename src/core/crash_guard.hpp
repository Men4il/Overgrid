#pragma once

#include <windows.h>
#include <string>

namespace overgrid::crash_guard {

struct PreviousCrashInfo {
    bool detected = false;
    bool caused_by_plugin = false;
    std::string plugin_id;
    std::string plugin_name;
    std::string reason;
    std::string timestamp;
};

/// Initializes crash guard file paths under %APPDATA%\GridOverlay and installs
/// stack guarantee + terminate/abort hooks. Call once early in startup.
void initialize();

/// Inspects crash_report.json and session_state.json from the previous run,
/// archives any crash report to last_crash.json, and marks the new session active.
PreviousCrashInfo inspect_previous_session_and_start();

/// Marks the current session as cleanly exited (call ONLY during normal shutdown, not crash).
void mark_session_clean_exit();

/// Persists breadcrumb before/after loading or unloading a plugin so even uncatchable
/// crashes (DllMain fastfail, heap corruption, abort) are attributed accurately.
void begin_plugin_load(const std::string& plugin_id, const std::string& plugin_name);
void end_plugin_load();
void begin_plugin_unload(const std::string& plugin_id, const std::string& plugin_name);
void end_plugin_unload();

/// Registers/unregisters loaded plugin DLL address ranges & directories for crash-safe attribution.
void register_plugin_module(const std::string& plugin_id, const std::string& plugin_name,
                            HMODULE module_handle, const std::wstring& plugin_dir);
void unregister_plugin_module(const std::string& plugin_id);

/// Crash-safe unhandled exception handler (no heap allocations, recursion guarded).
/// Writes crash_report.json identifying whether a plugin caused the exception.
void handle_unhandled_exception(EXCEPTION_POINTERS* ep);

/// Lock-free, nesting-safe RAII scope tracking which plugin callback is executing on this thread.
class PluginCallScope {
public:
    PluginCallScope(const char* plugin_id, const char* plugin_name = nullptr) noexcept;
    ~PluginCallScope() noexcept;

    PluginCallScope(const PluginCallScope&) = delete;
    PluginCallScope& operator=(const PluginCallScope&) = delete;

private:
    const char* prev_id_ = nullptr;
    const char* prev_name_ = nullptr;
};

} // namespace overgrid::crash_guard
