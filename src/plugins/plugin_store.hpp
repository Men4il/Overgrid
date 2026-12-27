#pragma once

#include "core/http_client.hpp"
#include "plugins/plugin_manager.hpp"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace overgrid {

enum class PluginTrustLevel {
    Community = 0,
    Verified = 1,
    Official = 2
};

struct PluginCatalogEntry {
    std::string id;
    std::string name;
    std::string version;
    std::string api_version = "4.0";
    std::string min_host_version;
    std::string author = "Community";
    std::string description;
    std::string kind = "logic";     // "theme", "widget", "logic", "bundle"
    std::string category = "other"; // "media", "widgets", "themes", "utilities", "integrations"
    std::vector<std::string> tags;
    std::vector<std::string> permissions;
    std::string repository;
    std::string homepage;
    std::string download_url;
    std::string sha256;
    uint64_t size_bytes = 0;
    std::string changelog;
    std::string updated_at;
    std::string source_registry;
    std::string registry_name;
    PluginTrustLevel trust = PluginTrustLevel::Community;
};

struct InstalledPluginSnapshot {
    std::string id;
    std::string name;
    std::string version;
    std::string update_repo;
    std::string asset_pattern;
    std::string source_registry;
    bool is_active = false;
};

enum class PluginStoreEventKind {
    CatalogSyncStateChanged,
    CatalogUpdated,
    CatalogOffline,
    CatalogError,
    DownloadProgress,
    PackageReady,
    OperationFailed,
    UpdatesChecked,
    PluginSubmitted
};

struct PluginStoreEvent {
    PluginStoreEventKind kind = PluginStoreEventKind::CatalogUpdated;
    std::string plugin_id;
    std::string plugin_name;
    std::string version;
    std::string message;
    bool manual = false;
    bool is_auto_update = false;
    float progress_01 = 0.0f; // 0..1
    std::wstring downloaded_file_path;
    std::wstring temp_root_dir;
    PluginInstallMeta install_meta;
    int updates_found = 0;
};

/// High-performance asynchronous federated plugin catalog, downloader, and auto-updater.
/// - Single condition-variable worker thread (true 0% idle CPU)
/// - Disk cache + HTTP ETag (If-None-Match / 304 Not Modified) for instant offline browsing
/// - Multi-registry federation + direct GitHub Releases (`owner/repo`) + direct `.goplugin` URLs
/// - Windows CNG SHA-256 verification & instant cancellation on shutdown
class PluginStore {
public:
    using EventCallback = std::function<void(const PluginStoreEvent&)>;

    explicit PluginStore(EventCallback on_event);
    ~PluginStore();

    void stop();

    /// Loads disk cache immediately (<1ms, safe offline).
    void load_cache();

    /// Refreshes all configured open-network registries asynchronously with ETag validation.
    void refresh_catalog_async(const std::vector<std::string>& registry_urls, bool manual);

    /// Checks installed plugins for updates (via registries + standalone GitHub repos)
    /// and optionally auto-downloads verified packages for hot-swap.
    void check_updates_async(const std::vector<std::string>& registry_urls,
                             const std::vector<InstalledPluginSnapshot>& installed,
                             bool manual,
                             bool auto_download);

    /// Downloads & verifies a catalog entry for installation or update.
    void download_entry_async(const PluginCatalogEntry& entry, bool is_auto_update = false);

    /// Installs from a user-supplied source: plugin ID, `owner/repo`, GitHub URL, or direct `.goplugin`/`.zip` URL.
    void install_from_source_async(const std::string& source_input,
                                   const std::vector<std::string>& registry_urls);

    /// Publishes a GitHub repository (`owner/repo` or `https://github.com/owner/repo`) with a `.goplugin`
    /// release to the open registry via the configured serverless `submitEndpoint` (no GitHub Issues needed!).
    void submit_github_plugin_async(const std::string& github_url_or_slug,
                                    const std::vector<std::string>& registry_urls);

    // Thread-safe snapshots for Direct2D UI rendering
    std::vector<PluginCatalogEntry> catalog_snapshot() const;
    std::vector<std::string> revoked_ids_snapshot() const;
    std::string submit_endpoint_snapshot() const;
    bool is_revoked(const std::string& plugin_id) const;
    std::optional<PluginCatalogEntry> find_catalog_entry(const std::string& plugin_id) const;
    std::optional<PluginCatalogEntry> find_available_update(const std::string& plugin_id) const;
    std::map<std::string, PluginCatalogEntry> available_updates_snapshot() const;
    std::optional<float> active_download_progress(const std::string& plugin_id) const;
    bool is_refreshing_catalog() const { return refreshing_.load(std::memory_order_acquire); }
    bool is_catalog_offline() const { return catalog_offline_.load(std::memory_order_acquire); }
    std::string last_status_message() const;

    static const char* trust_level_to_string(PluginTrustLevel t);
    static PluginTrustLevel trust_level_from_string(std::string_view s);
    static bool parse_github_repo_slug(std::string_view input, std::string& owner_out, std::string& repo_out);

private:
    struct Task {
        enum class Type { RefreshCatalog, CheckUpdates, DownloadEntry, InstallSource, SubmitRepo };
        Type type = Type::RefreshCatalog;
        std::vector<std::string> registry_urls;
        std::vector<InstalledPluginSnapshot> installed;
        PluginCatalogEntry entry;
        std::string source_input;
        bool manual = false;
        bool auto_download = false;
        bool is_auto_update = false;
    };

    struct RegistryCacheBucket {
        std::string url;
        std::string name;
        std::string etag;
        std::string updated_at;
        std::string submit_endpoint;
        std::vector<std::string> revoked_ids;
        std::vector<PluginCatalogEntry> entries;
    };

    void worker_loop();
    void enqueue(Task task);
    void emit(const PluginStoreEvent& ev);

    bool refresh_registries_sync(const std::vector<std::string>& registry_urls, bool manual,
                                 bool& any_offline_out, std::string& err_out);
    void rebuild_merged_catalog_locked();
    void save_cache_locked();

    bool resolve_github_release(const std::string& owner,
                                const std::string& repo,
                                const std::string& asset_pattern,
                                PluginCatalogEntry& out_entry,
                                std::string& err_out);

    void execute_download(const PluginCatalogEntry& entry, bool is_auto_update);
    void set_download_progress(const std::string& key, float p);
    void clear_download_progress(const std::string& key);

    EventCallback on_event_;
    HttpCancelToken cancel_;

    mutable std::mutex data_mu_;
    std::map<std::string, RegistryCacheBucket> registry_buckets_;
    std::vector<PluginCatalogEntry> merged_catalog_;
    std::vector<std::string> merged_revoked_ids_;
    std::string submit_endpoint_;
    std::map<std::string, PluginCatalogEntry> available_updates_;
    std::unordered_map<std::string, float> active_downloads_;
    std::string last_status_;

    std::atomic<bool> refreshing_{ false };
    std::atomic<bool> catalog_offline_{ false };

    std::mutex q_mu_;
    std::condition_variable q_cv_;
    std::deque<Task> queue_;
    bool stopping_ = false;
    std::thread worker_;
};

} // namespace overgrid
