#pragma once

#include "core/models.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace overgrid {

/// Asynchronous debounced atomic config persistence.
/// 100% schema-compatible with %APPDATA%\GridOverlay\config.json (v1 auto-migration + v2).
class ConfigStore {
public:
    ConfigStore();
    ~ConfigStore();

    static std::wstring app_data_dir();
    static std::wstring config_file_path();
    static std::wstring plugins_dir();
    static std::wstring plugins_data_dir();
    static std::wstring pending_plugin_updates_dir();
    static std::wstring plugin_backup_dir();
    static std::wstring registry_cache_path();

    OverlayConfig load();

    // Non-blocking: serializes snapshot and schedules debounced atomic write on background thread
    void save_async(const OverlayConfig& cfg);

    // Blocking flush (used on clean shutdown)
    void save_now(const OverlayConfig& cfg);

private:
    void worker_loop();
    static void write_atomic_utf8(const std::wstring& path, const std::string& content);

    std::mutex mutex_;
    std::condition_variable cv_;
    std::optional<OverlayConfig> pending_cfg_;
    bool has_pending_ = false;
    bool stopping_ = false;
    std::chrono::steady_clock::time_point due_time_;
    std::thread worker_;
};

} // namespace overgrid
