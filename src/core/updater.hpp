#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace overgrid {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    int build = 0;
    bool valid = false;

    bool operator==(const SemVer& o) const = default;
    auto operator<=>(const SemVer& o) const {
        if (auto c = major <=> o.major; c != 0) return c;
        if (auto c = minor <=> o.minor; c != 0) return c;
        if (auto c = patch <=> o.patch; c != 0) return c;
        return build <=> o.build;
    }
};

SemVer parse_semver(std::string_view tag_or_version);
bool is_newer_version(std::string_view remote_tag, std::string_view current_version);

enum class UpdateStatus {
    Idle,
    Checking,
    Offline,
    UpToDate,
    Downloading,
    ReadyToRestart,
    Failed
};

struct UpdateEvent {
    UpdateStatus status = UpdateStatus::Idle;
    bool manual_check = false;
    std::string latest_version;
    std::string release_name;
    std::string error_message;
    std::wstring staged_exe_path;
    std::wstring staged_dir;
    std::wstring temp_root_dir;
};

struct UpdateRelaunchPlan {
    bool active = false;
    std::wstring exe_path;
    std::string old_version;
    std::wstring cleanup_dir;
};

/// Native zero-dependency GitHub Releases auto-updater using WinHTTP + Windows CNG SHA-256.
class AutoUpdater {
public:
    using EventCallback = std::function<void(const UpdateEvent&)>;

    explicit AutoUpdater(EventCallback on_event);
    ~AutoUpdater();

    /// Starts an asynchronous GitHub release check (and automatic download/staging if newer).
    /// Returns false if a check/download is already in progress.
    bool check_async(bool manual_check, bool auto_download);

    /// Requests cancellation and joins the background worker thread cleanly.
    void stop();

    bool is_busy() const { return busy_.load(std::memory_order_acquire); }

    /// Atomically swaps the running GridOverlay.exe with the staged executable (with rollback on error).
    static bool apply_staged_update(const std::wstring& staged_exe,
                                    const std::wstring& staged_dir,
                                    std::wstring& out_exe_path,
                                    std::string& out_error);

    /// Launches the newly updated executable after the current process releases its mutex.
    static bool launch_updated_instance(const std::wstring& exe_path,
                                        DWORD wait_pid,
                                        const std::string& old_version,
                                        const std::wstring& cleanup_dir);

    /// Waits for the previous process PID to exit (called on startup when --wait-pid is passed).
    static void wait_for_previous_pid(DWORD pid);

    /// Deletes leftover GridOverlay.exe.old and the temporary update directory after relaunch.
    static void cleanup_after_update(const std::wstring& cleanup_dir);

private:
    void worker_run(bool manual_check, bool auto_download);
    void emit(const UpdateEvent& ev);
    void abort_active_http();

    EventCallback on_event_;
    std::atomic<bool> busy_{ false };
    std::atomic<bool> cancel_{ false };
    std::mutex http_mu_;
    void* active_req_ = nullptr;
    void* active_conn_ = nullptr;
    void* active_session_ = nullptr;
    std::mutex thread_mu_;
    std::thread worker_;
};

} // namespace overgrid
