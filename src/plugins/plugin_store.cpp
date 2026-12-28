#include "plugins/plugin_store.hpp"
#include "core/config_store.hpp"
#include "core/json.hpp"
#include "core/types.hpp"
#include "core/updater.hpp"
#include "core/version.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace overgrid {

namespace {

std::wstring sanitize_id_for_path(std::string_view s) {
    std::wstring out;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') {
            out.push_back(static_cast<wchar_t>(c));
        }
    }
    if (out.empty()) out = L"plugin";
    return out;
}

std::string trim_copy(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        sv.remove_suffix(1);
    return std::string(sv);
}

PluginCatalogEntry entry_from_json(const JsonValue& o, const std::string& reg_url, const std::string& reg_name) {
    PluginCatalogEntry e;
    if (auto* p = o.find_ci("id")) e.id = p->as_string();
    if (auto* p = o.find_ci("name")) e.name = p->as_string();
    if (auto* p = o.find_ci("version")) e.version = p->as_string();
    if (auto* p = o.find_ci("apiVersion"); p && !p->as_string().empty()) e.api_version = p->as_string();
    if (auto* p = o.find_ci("minHostVersion")) e.min_host_version = p->as_string();
    if (auto* p = o.find_ci("author"); p && !p->as_string().empty()) e.author = p->as_string();
    if (auto* p = o.find_ci("description")) e.description = p->as_string();
    if (auto* p = o.find_ci("kind"); p && !p->as_string().empty()) e.kind = p->as_string();
    if (auto* p = o.find_ci("category"); p && !p->as_string().empty()) e.category = to_lower_ascii(p->as_string());
    if (auto* p = o.find_ci("repository")) e.repository = p->as_string();
    if (auto* p = o.find_ci("homepage")) e.homepage = p->as_string();
    if (auto* p = o.find_ci("downloadUrl")) e.download_url = p->as_string();
    if (auto* p = o.find_ci("sha256")) e.sha256 = to_lower_ascii(p->as_string());
    if (auto* p = o.find_ci("sizeBytes"); p && p->is_number()) {
        double d = p->as_double(0.0);
        if (d > 0.0) e.size_bytes = static_cast<uint64_t>(d);
    }
    if (auto* p = o.find_ci("changelog")) e.changelog = p->as_string();
    if (auto* p = o.find_ci("updatedAt")) e.updated_at = p->as_string();
    if (auto* p = o.find_ci("trustLevel")) e.trust = PluginStore::trust_level_from_string(p->as_string());

    auto read_arr = [&](const char* key, std::vector<std::string>& dst) {
        if (auto* arr = o.find_ci(key); arr && arr->is_array()) {
            for (const auto& x : arr->as_array()) {
                if (x.is_string() && !x.as_string().empty()) dst.push_back(x.as_string());
            }
        }
    };
    read_arr("tags", e.tags);
    read_arr("permissions", e.permissions);

    if (e.name.empty()) e.name = e.id;
    if (e.category.empty() || e.category == "other") {
        std::string lk = to_lower_ascii(e.kind);
        if (lk == "theme") e.category = "themes";
        else if (lk == "widget") e.category = "widgets";
        else e.category = "utilities";
    }
    e.source_registry = reg_url;
    e.registry_name = reg_name;
    return e;
}

JsonValue entry_to_json(const PluginCatalogEntry& e) {
    JsonValue o = JsonValue::Object{};
    o["id"] = e.id;
    o["name"] = e.name;
    o["version"] = e.version;
    o["apiVersion"] = e.api_version;
    o["minHostVersion"] = e.min_host_version;
    o["author"] = e.author;
    o["description"] = e.description;
    o["kind"] = e.kind;
    o["category"] = e.category;
    o["repository"] = e.repository;
    o["homepage"] = e.homepage;
    o["downloadUrl"] = e.download_url;
    o["sha256"] = e.sha256;
    o["sizeBytes"] = static_cast<double>(e.size_bytes);
    o["changelog"] = e.changelog;
    o["updatedAt"] = e.updated_at;
    o["trustLevel"] = PluginStore::trust_level_to_string(e.trust);
    JsonValue::Array tags, perms;
    for (const auto& t : e.tags) tags.emplace_back(t);
    for (const auto& p : e.permissions) perms.emplace_back(p);
    o["tags"] = std::move(tags);
    o["permissions"] = std::move(perms);
    return o;
}

bool is_compatible_with_host(const PluginCatalogEntry& e) {
    if (!e.min_host_version.empty() && is_newer_version(e.min_host_version, kAppVersion)) {
        return false;
    }
    if (!e.api_version.empty()) {
        SemVer av = parse_semver(e.api_version);
        if (av.valid && av.major > OVERGRID_PLUGIN_ABI_VERSION_V5) return false;
    }
    return true;
}

} // namespace

const char* PluginStore::trust_level_to_string(PluginTrustLevel t) {
    switch (t) {
        case PluginTrustLevel::Official: return "official";
        case PluginTrustLevel::Verified: return "verified";
        default:                         return "community";
    }
}

PluginTrustLevel PluginStore::trust_level_from_string(std::string_view s) {
    std::string low = to_lower_ascii(s);
    if (low == "official") return PluginTrustLevel::Official;
    if (low == "verified") return PluginTrustLevel::Verified;
    return PluginTrustLevel::Community;
}

bool PluginStore::parse_github_repo_slug(std::string_view input, std::string& owner_out, std::string& repo_out) {
    std::string s = trim_copy(input);
    if (s.empty()) return false;

    if (s.rfind("github:", 0) == 0) {
        s = s.substr(7);
    } else if (s.rfind("https://github.com/", 0) == 0) {
        s = s.substr(19);
    } else if (s.rfind("http://github.com/", 0) == 0) {
        s = s.substr(18);
    } else if (s.rfind("github.com/", 0) == 0) {
        s = s.substr(11);
    } else if (s.find("://") != std::string::npos) {
        return false; // Non-GitHub URL
    }

    // Trim query/fragment/trailing slashes
    if (size_t q = s.find_first_of("?#"); q != std::string::npos) s.resize(q);
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    while (!s.empty() && s.back() == '/') s.pop_back();

    size_t slash = s.find('/');
    if (slash == std::string::npos) return false;
    std::string owner = s.substr(0, slash);
    std::string rest = s.substr(slash + 1);
    if (size_t slash2 = rest.find('/'); slash2 != std::string::npos) {
        // Ignore subpaths like /releases/latest
        rest = rest.substr(0, slash2);
    }
    if (rest.size() > 4 && rest.ends_with(".git")) rest.resize(rest.size() - 4);

    auto valid_seg = [](const std::string& seg) {
        if (seg.empty() || seg.size() > 100) return false;
        for (char c : seg) {
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
            if (!ok) return false;
        }
        return true;
    };
    if (!valid_seg(owner) || !valid_seg(rest)) return false;

    owner_out = std::move(owner);
    repo_out = std::move(rest);
    return true;
}

PluginStore::PluginStore(EventCallback on_event)
    : on_event_(std::move(on_event)) {
    load_cache();
    worker_ = std::thread([this] { worker_loop(); });
}

PluginStore::~PluginStore() {
    stop();
}

void PluginStore::stop() {
    cancel_.cancel();
    {
        std::lock_guard lock(q_mu_);
        stopping_ = true;
        queue_.clear();
    }
    q_cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void PluginStore::emit(const PluginStoreEvent& ev) {
    if (on_event_ && !cancel_.is_cancelled()) {
        on_event_(ev);
    }
}

void PluginStore::enqueue(Task task) {
    {
        std::lock_guard lock(q_mu_);
        if (stopping_) return;
        // Deduplicate queued catalog refreshes so repeated tab clicks / button presses never pile up
        if (task.type == Task::Type::RefreshCatalog) {
            for (auto& existing : queue_) {
                if (existing.type == Task::Type::RefreshCatalog) {
                    existing.registry_urls = std::move(task.registry_urls);
                    existing.manual = existing.manual || task.manual;
                    return;
                }
            }
        }
        queue_.push_back(std::move(task));
    }
    q_cv_.notify_one();
}

void PluginStore::load_cache() {
    try {
        fs::path p(ConfigStore::registry_cache_path());
        if (!fs::exists(p)) return;
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs) return;
        std::ostringstream ss;
        ss << ifs.rdbuf();
        auto parsed = JsonValue::parse(ss.str());
        if (!parsed || !parsed->is_object()) return;

        std::lock_guard lock(data_mu_);
        registry_buckets_.clear();
        if (auto* regs = parsed->find_ci("registries"); regs && regs->is_array()) {
            for (const auto& r : regs->as_array()) {
                if (!r.is_object()) continue;
                RegistryCacheBucket b;
                if (auto* u = r.find_ci("url")) b.url = u->as_string();
                if (auto* n = r.find_ci("name")) b.name = n->as_string();
                if (auto* et = r.find_ci("etag")) b.etag = et->as_string();
                if (auto* up = r.find_ci("updatedAt")) b.updated_at = up->as_string();
                if (auto* se = r.find_ci("submitEndpoint")) b.submit_endpoint = se->as_string();
                if (b.url.empty()) continue;
                if (auto* rev = r.find_ci("revokedIds"); rev && rev->is_array()) {
                    for (const auto& rv : rev->as_array()) {
                        if (rv.is_string() && !rv.as_string().empty()) b.revoked_ids.push_back(rv.as_string());
                    }
                }
                if (auto* pls = r.find_ci("plugins"); pls && pls->is_array()) {
                    for (const auto& pe : pls->as_array()) {
                        if (!pe.is_object()) continue;
                        auto ent = entry_from_json(pe, b.url, b.name);
                        if (!ent.id.empty()) b.entries.push_back(std::move(ent));
                    }
                }
                registry_buckets_[b.url] = std::move(b);
            }
        }
        rebuild_merged_catalog_locked();
    } catch (...) {}
}

void PluginStore::save_cache_locked() {
    try {
        JsonValue root = JsonValue::Object{};
        root["schemaVersion"] = 1;
        JsonValue::Array regs;
        for (const auto& [_, b] : registry_buckets_) {
            JsonValue ro = JsonValue::Object{};
            ro["url"] = b.url;
            ro["name"] = b.name;
            ro["etag"] = b.etag;
            ro["updatedAt"] = b.updated_at;
            ro["submitEndpoint"] = b.submit_endpoint;
            JsonValue::Array rev, pls;
            for (const auto& r : b.revoked_ids) rev.emplace_back(r);
            for (const auto& e : b.entries) pls.push_back(entry_to_json(e));
            ro["revokedIds"] = std::move(rev);
            ro["plugins"] = std::move(pls);
            regs.push_back(std::move(ro));
        }
        root["registries"] = std::move(regs);

        fs::path p(ConfigStore::registry_cache_path());
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        fs::path tmp = p;
        tmp += L".tmp";
        {
            std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
            if (!ofs) return;
            std::string txt = root.dump(true, 2);
            ofs.write(txt.data(), static_cast<std::streamsize>(txt.size()));
            ofs.flush();
        }
        MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } catch (...) {}
}

void PluginStore::rebuild_merged_catalog_locked() {
    merged_revoked_ids_.clear();
    submit_endpoint_.clear();
    std::unordered_set<std::string> revoked_low;
    for (const auto& [_, bucket] : registry_buckets_) {
        if (submit_endpoint_.empty() && !bucket.submit_endpoint.empty()) {
            submit_endpoint_ = bucket.submit_endpoint;
        }
        for (const auto& rid : bucket.revoked_ids) {
            std::string low = to_lower_ascii(rid);
            if (!low.empty() && revoked_low.insert(low).second) {
                merged_revoked_ids_.push_back(rid);
            }
        }
    }

    std::map<std::string, PluginCatalogEntry> dedup;
    for (const auto& [_, bucket] : registry_buckets_) {
        for (const auto& e : bucket.entries) {
            if (revoked_low.contains(to_lower_ascii(e.id))) continue;
            auto it = dedup.find(e.id);
            if (it == dedup.end()) {
                dedup.emplace(e.id, e);
            } else {
                // Prefer higher trust level, then newer version
                bool take = false;
                if (static_cast<int>(e.trust) > static_cast<int>(it->second.trust)) {
                    take = true;
                } else if (e.trust == it->second.trust && is_newer_version(e.version, it->second.version)) {
                    take = true;
                }
                if (take) it->second = e;
            }
        }
    }

    merged_catalog_.clear();
    merged_catalog_.reserve(dedup.size());
    for (auto& [_, e] : dedup) {
        if (auto uit = available_updates_.find(e.id); uit != available_updates_.end()) {
            const auto& upd = uit->second;
            if (!upd.version.empty() && !upd.download_url.empty() &&
                is_newer_version(upd.version, e.version)) {
                e.version = upd.version;
                e.download_url = upd.download_url;
                e.sha256 = upd.sha256;
                e.size_bytes = upd.size_bytes;
                if (!upd.repository.empty()) e.repository = upd.repository;
            }
        }
        merged_catalog_.push_back(std::move(e));
    }

    // Sort: Official -> Verified -> Community, then alphabetically by name
    std::stable_sort(merged_catalog_.begin(), merged_catalog_.end(), [](const PluginCatalogEntry& a, const PluginCatalogEntry& b) {
        if (a.trust != b.trust) return static_cast<int>(a.trust) > static_cast<int>(b.trust);
        return to_lower_ascii(a.name) < to_lower_ascii(b.name);
    });
}

void PluginStore::refresh_catalog_async(const std::vector<std::string>& registry_urls, bool manual) {
    Task t;
    t.type = Task::Type::RefreshCatalog;
    t.registry_urls = registry_urls;
    t.manual = manual;
    enqueue(std::move(t));
}

void PluginStore::check_updates_async(const std::vector<std::string>& registry_urls,
                                      const std::vector<InstalledPluginSnapshot>& installed,
                                      bool manual,
                                      bool auto_download) {
    Task t;
    t.type = Task::Type::CheckUpdates;
    t.registry_urls = registry_urls;
    t.installed = installed;
    t.manual = manual;
    t.auto_download = auto_download;
    enqueue(std::move(t));
}

void PluginStore::download_entry_async(const PluginCatalogEntry& entry, bool is_auto_update) {
    Task t;
    t.type = Task::Type::DownloadEntry;
    t.entry = entry;
    t.is_auto_update = is_auto_update;
    enqueue(std::move(t));
}

void PluginStore::install_from_source_async(const std::string& source_input,
                                            const std::vector<std::string>& registry_urls) {
    Task t;
    t.type = Task::Type::InstallSource;
    t.source_input = trim_copy(source_input);
    t.registry_urls = registry_urls;
    t.manual = true;
    enqueue(std::move(t));
}

void PluginStore::submit_github_plugin_async(const std::string& github_url_or_slug,
                                             const std::vector<std::string>& registry_urls) {
    Task t;
    t.type = Task::Type::SubmitRepo;
    t.source_input = trim_copy(github_url_or_slug);
    t.registry_urls = registry_urls;
    t.manual = true;
    enqueue(std::move(t));
}

std::vector<PluginCatalogEntry> PluginStore::catalog_snapshot() const {
    std::lock_guard lock(data_mu_);
    return merged_catalog_;
}

std::vector<std::string> PluginStore::revoked_ids_snapshot() const {
    std::lock_guard lock(data_mu_);
    return merged_revoked_ids_;
}

std::string PluginStore::submit_endpoint_snapshot() const {
    std::lock_guard lock(data_mu_);
    return submit_endpoint_;
}

bool PluginStore::is_revoked(const std::string& plugin_id) const {
    if (plugin_id.empty()) return false;
    std::string low = to_lower_ascii(plugin_id);
    std::lock_guard lock(data_mu_);
    for (const auto& r : merged_revoked_ids_) {
        if (to_lower_ascii(r) == low) return true;
    }
    return false;
}

std::optional<PluginCatalogEntry> PluginStore::find_catalog_entry(const std::string& plugin_id) const {
    std::lock_guard lock(data_mu_);
    for (const auto& e : merged_catalog_) {
        if (e.id == plugin_id) return e;
    }
    return std::nullopt;
}

std::optional<PluginCatalogEntry> PluginStore::find_available_update(const std::string& plugin_id) const {
    std::lock_guard lock(data_mu_);
    if (auto it = available_updates_.find(plugin_id); it != available_updates_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::map<std::string, PluginCatalogEntry> PluginStore::available_updates_snapshot() const {
    std::lock_guard lock(data_mu_);
    return available_updates_;
}

std::optional<float> PluginStore::active_download_progress(const std::string& plugin_id) const {
    std::lock_guard lock(data_mu_);
    if (auto it = active_downloads_.find(plugin_id); it != active_downloads_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::string PluginStore::last_status_message() const {
    std::lock_guard lock(data_mu_);
    return last_status_;
}

void PluginStore::set_download_progress(const std::string& key, float p) {
    std::lock_guard lock(data_mu_);
    active_downloads_[key] = std::clamp(p, 0.0f, 1.0f);
}

void PluginStore::clear_download_progress(const std::string& key) {
    std::lock_guard lock(data_mu_);
    active_downloads_.erase(key);
}

bool PluginStore::refresh_registries_sync(const std::vector<std::string>& registry_urls, bool manual,
                                          bool& any_offline_out, std::string& err_out) {
    any_offline_out = false;
    err_out.clear();

    LocalNetState net = query_local_network_state();
    if (net == LocalNetState::Disconnected || (!manual && net != LocalNetState::Internet)) {
        any_offline_out = true;
        catalog_offline_.store(true, std::memory_order_release);
        {
            std::lock_guard lock(data_mu_);
            last_status_ = "Автономный режим (локальный кэш каталога)";
        }
        return false;
    }

    refreshing_.store(true, std::memory_order_release);
    {
        PluginStoreEvent sev;
        sev.kind = PluginStoreEventKind::CatalogSyncStateChanged;
        emit(sev);
    }
    struct RefreshReset {
        PluginStore* self;
        std::atomic<bool>& flag;
        ~RefreshReset() {
            flag.store(false, std::memory_order_release);
            PluginStoreEvent sev;
            sev.kind = PluginStoreEventKind::CatalogSyncStateChanged;
            self->emit(sev);
        }
    } reset_guard{ this, refreshing_ };

    bool any_ok = false;
    bool cache_dirty = false;
    std::vector<std::string> urls = registry_urls;
    if (urls.empty()) urls.push_back(kDefaultPluginRegistryUrl);

    for (const auto& url : urls) {
        if (cancel_.is_cancelled()) return false;
        if (url.empty()) continue;

        std::string cached_etag;
        bool need_full_fetch = manual;
        {
            std::lock_guard lock(data_mu_);
            if (auto it = registry_buckets_.find(url); it != registry_buckets_.end()) {
                cached_etag = it->second.etag;
                if (it->second.submit_endpoint.empty()) {
                    need_full_fetch = true;
                }
            } else {
                need_full_fetch = true;
            }
        }

        HttpGetOptions opts;
        opts.extra_headers = need_full_fetch
            ? L"Accept: application/json\r\nCache-Control: no-cache\r\n"
            : L"Accept: application/json\r\n";
        if (!need_full_fetch) {
            opts.if_none_match_etag = cached_etag;
        }
        opts.max_bytes = 4 * 1024 * 1024;

        auto make_fetch_url = [&](const std::string& base_url) -> std::string {
            if (!need_full_fetch) return base_url;
            char sep = (base_url.find('?') == std::string::npos) ? '?' : '&';
            return base_url + sep + "_cb=" + std::to_string(GetTickCount64());
        };

        auto http = http_client::get_string(utf8_to_wide(make_fetch_url(url)), opts, cancel_);
        if (cancel_.is_cancelled()) return false;

        // Automatic mirror fallback between GitHub Pages and raw.githubusercontent.com
        if (!http.ok && !http.not_modified) {
            std::string mirror_url;
            if (url == kDefaultPluginRegistryUrl) mirror_url = kFallbackPluginRegistryUrl;
            else if (url == kFallbackPluginRegistryUrl) mirror_url = kDefaultPluginRegistryUrl;
            if (!mirror_url.empty()) {
                HttpGetOptions mirror_opts = opts;
                mirror_opts.if_none_match_etag.clear();
                auto mhttp = http_client::get_string(utf8_to_wide(make_fetch_url(mirror_url)), mirror_opts, cancel_);
                if (cancel_.is_cancelled()) return false;
                if (mhttp.ok || mhttp.not_modified) {
                    http = std::move(mhttp);
                }
            }
        }

        if (http.not_modified) {
            any_ok = true;
            continue;
        }
        if (!http.ok) {
            if (http.offline) any_offline_out = true;
            if (err_out.empty()) err_out = http.error;
            continue;
        }

        auto parsed = JsonValue::parse(http.body);
        if (!parsed || !parsed->is_object()) {
            if (err_out.empty()) err_out = "Некорректный JSON реестра плагинов";
            continue;
        }

        RegistryCacheBucket bucket;
        bucket.url = url;
        if (auto* n = parsed->find_ci("name")) bucket.name = n->as_string();
        if (bucket.name.empty()) bucket.name = "Реестр плагинов";
        if (auto* up = parsed->find_ci("updatedAt")) bucket.updated_at = up->as_string();
        if (auto* se = parsed->find_ci("submitEndpoint")) bucket.submit_endpoint = se->as_string();
        bucket.etag = http.etag;

        if (auto* rev = parsed->find_ci("revokedIds"); rev && rev->is_array()) {
            for (const auto& rv : rev->as_array()) {
                if (rv.is_string() && !rv.as_string().empty()) bucket.revoked_ids.push_back(rv.as_string());
            }
        }
        if (auto* pls = parsed->find_ci("plugins"); pls && pls->is_array()) {
            for (const auto& item : pls->as_array()) {
                if (!item.is_object()) continue;
                auto ent = entry_from_json(item, url, bucket.name);
                if (!ent.id.empty()) bucket.entries.push_back(std::move(ent));
            }
        }

        {
            std::lock_guard lock(data_mu_);
            registry_buckets_[url] = std::move(bucket);
            cache_dirty = true;
        }
        any_ok = true;
    }

    // Prune removed registries from cache
    {
        std::lock_guard lock(data_mu_);
        for (auto it = registry_buckets_.begin(); it != registry_buckets_.end(); ) {
            if (std::find(urls.begin(), urls.end(), it->first) == urls.end()) {
                it = registry_buckets_.erase(it);
                cache_dirty = true;
            } else {
                ++it;
            }
        }
        rebuild_merged_catalog_locked();
        if (cache_dirty) save_cache_locked();
        if (any_ok) {
            catalog_offline_.store(false, std::memory_order_release);
            last_status_ = "Каталог обновлён (" + std::to_string(merged_catalog_.size()) + ")";
        } else if (any_offline_out) {
            catalog_offline_.store(true, std::memory_order_release);
            last_status_ = "Нет сети — показан локальный кэш";
        } else if (!err_out.empty()) {
            last_status_ = err_out;
        }
    }

    return any_ok;
}

bool PluginStore::resolve_github_release(const std::string& owner,
                                         const std::string& repo,
                                         const std::string& asset_pattern,
                                         PluginCatalogEntry& out_entry,
                                         std::string& err_out) {
    std::wstring api_url = L"https://api.github.com/repos/" +
                           utf8_to_wide(owner) + L"/" + utf8_to_wide(repo) + L"/releases/latest";
    HttpGetOptions opts;
    opts.extra_headers = L"Accept: application/vnd.github+json\r\n";
    opts.max_bytes = 2 * 1024 * 1024;
    auto http = http_client::get_string(api_url, opts, cancel_);
    if (cancel_.is_cancelled()) {
        err_out = "Отменено";
        return false;
    }
    if (!http.ok) {
        err_out = http.offline ? "Нет подключения к GitHub" : http.error;
        return false;
    }

    auto parsed = JsonValue::parse(http.body);
    if (!parsed || !parsed->is_object()) {
        err_out = "Не удалось разобрать ответ GitHub Releases";
        return false;
    }

    const auto& root = *parsed;
    std::string tag;
    if (auto* t = root.find_ci("tag_name")) tag = t->as_string();
    auto* assets = root.find_ci("assets");
    if (!assets || !assets->is_array()) {
        err_out = "В последнем релизе " + owner + "/" + repo + " нет файлов";
        return false;
    }

    std::string pat_low = to_lower_ascii(asset_pattern);
    int best_score = -1;
    std::string best_url, best_sha;
    uint64_t best_size = 0;

    for (const auto& item : assets->as_array()) {
        if (!item.is_object()) continue;
        auto* nv = item.find_ci("name");
        auto* uv = item.find_ci("browser_download_url");
        if (!nv || !uv || !nv->is_string() || !uv->is_string()) continue;

        std::string name = nv->as_string();
        std::string low = to_lower_ascii(name);
        int score = -1;
        if (low.ends_with(".goplugin")) score = 50;
        else if (low.ends_with(".zip")) score = 25;
        else continue;

        if (!pat_low.empty() && low.find(pat_low) != std::string::npos) score += 30;
        if (low.find("win-x64") != std::string::npos || low.find("x64") != std::string::npos) score += 15;
        if (low.find("native") != std::string::npos) score += 10;

        if (score > best_score) {
            best_score = score;
            best_url = uv->as_string();
            best_size = 0;
            best_sha.clear();
            if (auto* sz = item.find_ci("size"); sz && sz->is_number()) {
                double d = sz->as_double(0.0);
                if (d > 0.0) best_size = static_cast<uint64_t>(d);
            }
            if (auto* dig = item.find_ci("digest"); dig && dig->is_string()) {
                std::string ds = to_lower_ascii(dig->as_string());
                if (ds.rfind("sha256:", 0) == 0 && ds.size() == 7 + 64) {
                    best_sha = ds.substr(7);
                }
            }
        }
    }

    if (best_score < 0 || best_url.empty()) {
        err_out = "В релизе " + owner + "/" + repo + " не найден архив .goplugin или .zip";
        return false;
    }

    if (out_entry.name.empty()) out_entry.name = repo;
    if (out_entry.author.empty() || out_entry.author == "Community") out_entry.author = owner;
    std::string clean_ver = trim_copy(tag);
    if (clean_ver.size() >= 2 && (clean_ver[0] == 'v' || clean_ver[0] == 'V') &&
        clean_ver[1] >= '0' && clean_ver[1] <= '9') {
        clean_ver.erase(clean_ver.begin());
    }
    out_entry.version = clean_ver;
    out_entry.repository = "https://github.com/" + owner + "/" + repo;
    out_entry.download_url = best_url;
    out_entry.sha256 = best_sha;
    out_entry.size_bytes = best_size;
    return true;
}

void PluginStore::execute_download(const PluginCatalogEntry& entry_in, bool is_auto_update) {
    PluginCatalogEntry entry = entry_in;
    std::string track_key = entry.id.empty() ? entry.name : entry.id;

    if (!entry.id.empty() && is_revoked(entry.id)) {
        PluginStoreEvent ev;
        ev.kind = PluginStoreEventKind::OperationFailed;
        ev.plugin_id = entry.id;
        ev.plugin_name = entry.name;
        ev.is_auto_update = is_auto_update;
        ev.message = "Плагин заблокирован по соображениям безопасности (revokedIds)";
        emit(ev);
        return;
    }

    // If catalog entry points to a GitHub repo without a direct downloadUrl, resolve latest release on the fly
    if (entry.download_url.empty() && !entry.repository.empty()) {
        std::string owner, repo;
        if (parse_github_repo_slug(entry.repository, owner, repo)) {
            std::string res_err;
            if (!resolve_github_release(owner, repo, "", entry, res_err)) {
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::OperationFailed;
                ev.plugin_id = entry.id;
                ev.plugin_name = entry.name;
                ev.is_auto_update = is_auto_update;
                ev.message = res_err;
                emit(ev);
                return;
            }
        }
    }

    if (entry.download_url.empty()) {
        PluginStoreEvent ev;
        ev.kind = PluginStoreEventKind::OperationFailed;
        ev.plugin_id = entry.id;
        ev.plugin_name = entry.name;
        ev.is_auto_update = is_auto_update;
        ev.message = "У плагина не указана ссылка на скачивание";
        emit(ev);
        return;
    }

    if (!is_compatible_with_host(entry)) {
        PluginStoreEvent ev;
        ev.kind = PluginStoreEventKind::OperationFailed;
        ev.plugin_id = entry.id;
        ev.plugin_name = entry.name;
        ev.is_auto_update = is_auto_update;
        ev.message = "Плагин требует более новую версию Overgrid (v" + entry.min_host_version + ")";
        emit(ev);
        return;
    }

    set_download_progress(track_key, 0.01f);
    {
        PluginStoreEvent ev;
        ev.kind = PluginStoreEventKind::DownloadProgress;
        ev.plugin_id = entry.id;
        ev.plugin_name = entry.name;
        ev.version = entry.version;
        ev.is_auto_update = is_auto_update;
        ev.progress_01 = 0.01f;
        emit(ev);
    }

    std::error_code ec;
    fs::path temp_root = fs::temp_directory_path(ec) /
                         (L"OvergridPluginDl_" + sanitize_id_for_path(track_key) + L"_" + std::to_wstring(GetTickCount64()));
    fs::path dl_path = temp_root / (sanitize_id_for_path(track_key) + L".goplugin");

    uint64_t written = 0;
    std::string dl_err;
    bool ok = http_client::download_file(
        utf8_to_wide(entry.download_url),
        dl_path,
        cancel_,
        written,
        dl_err,
        [this, track_key, entry, is_auto_update](uint64_t got, uint64_t total) {
            float p = total > 0 ? std::clamp(static_cast<float>(got) / static_cast<float>(total), 0.02f, 0.99f) : 0.5f;
            set_download_progress(track_key, p);
            PluginStoreEvent pev;
            pev.kind = PluginStoreEventKind::DownloadProgress;
            pev.plugin_id = entry.id;
            pev.plugin_name = entry.name;
            pev.version = entry.version;
            pev.is_auto_update = is_auto_update;
            pev.progress_01 = p;
            emit(pev);
        });

    clear_download_progress(track_key);

    if (!ok) {
        fs::remove_all(temp_root, ec);
        if (!cancel_.is_cancelled()) {
            PluginStoreEvent ev;
            ev.kind = PluginStoreEventKind::OperationFailed;
            ev.plugin_id = entry.id;
            ev.plugin_name = entry.name;
            ev.is_auto_update = is_auto_update;
            ev.message = dl_err;
            emit(ev);
        }
        return;
    }

    if (entry.size_bytes > 0 && written != entry.size_bytes) {
        fs::remove_all(temp_root, ec);
        PluginStoreEvent ev;
        ev.kind = PluginStoreEventKind::OperationFailed;
        ev.plugin_id = entry.id;
        ev.plugin_name = entry.name;
        ev.is_auto_update = is_auto_update;
        ev.message = "Размер скачанного плагина не совпадает с реестром";
        emit(ev);
        return;
    }

    std::string actual_sha;
    http_client::compute_file_sha256_hex(dl_path, actual_sha);
    if (!entry.sha256.empty() && actual_sha != entry.sha256) {
        fs::remove_all(temp_root, ec);
        PluginStoreEvent ev;
        ev.kind = PluginStoreEventKind::OperationFailed;
        ev.plugin_id = entry.id;
        ev.plugin_name = entry.name;
        ev.is_auto_update = is_auto_update;
        ev.message = "Контрольная сумма SHA-256 плагина не совпадает";
        emit(ev);
        return;
    }

    // Clear available update badge for this plugin once package is ready
    if (!entry.id.empty()) {
        std::lock_guard lock(data_mu_);
        available_updates_.erase(entry.id);
    }

    PluginInstallMeta meta;
    meta.source_registry = entry.source_registry;
    meta.download_url = entry.download_url;
    meta.installed_sha256 = actual_sha;
    meta.trust_level = trust_level_to_string(entry.trust);
    std::string gh_owner, gh_repo;
    if (parse_github_repo_slug(entry.repository, gh_owner, gh_repo)) {
        meta.update_repo = gh_owner + "/" + gh_repo;
    }

    PluginStoreEvent ev;
    ev.kind = PluginStoreEventKind::PackageReady;
    ev.plugin_id = entry.id;
    ev.plugin_name = entry.name;
    ev.version = entry.version;
    ev.is_auto_update = is_auto_update;
    ev.progress_01 = 1.0f;
    ev.downloaded_file_path = dl_path.wstring();
    ev.temp_root_dir = temp_root.wstring();
    ev.install_meta = std::move(meta);
    emit(ev);
}

void PluginStore::worker_loop() {
    while (true) {
        Task task;
        {
            std::unique_lock lock(q_mu_);
            q_cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) break;
            task = std::move(queue_.front());
            queue_.pop_front();
        }

        if (cancel_.is_cancelled()) break;

        if (task.type == Task::Type::RefreshCatalog) {
            bool offline = false;
            std::string err;
            bool ok = refresh_registries_sync(task.registry_urls, task.manual, offline, err);
            if (cancel_.is_cancelled()) break;

            PluginStoreEvent ev;
            ev.manual = task.manual;
            if (ok) {
                ev.kind = PluginStoreEventKind::CatalogUpdated;
                ev.message = last_status_message();
            } else if (offline) {
                ev.kind = PluginStoreEventKind::CatalogOffline;
                ev.message = "Нет интернета — отображён локальный кэш каталога";
            } else {
                ev.kind = PluginStoreEventKind::CatalogError;
                ev.message = err.empty() ? "Не удалось загрузить каталог плагинов" : err;
            }
            emit(ev);
        } else if (task.type == Task::Type::CheckUpdates) {
            bool offline = false;
            std::string err;
            refresh_registries_sync(task.registry_urls, task.manual, offline, err);
            if (cancel_.is_cancelled()) break;
            if (offline && !task.manual) {
                continue;
            }

            std::vector<PluginCatalogEntry> to_auto_download;
            std::map<std::string, PluginCatalogEntry> found_updates;

            for (const auto& inst : task.installed) {
                if (cancel_.is_cancelled()) break;
                std::optional<PluginCatalogEntry> remote = find_catalog_entry(inst.id);

                // Check GitHub Releases directly when the plugin has a standalone GitHub repository
                // (not only if missing from registry, but also when registry.json hasn't synced yet).
                std::string repo_source = !inst.update_repo.empty()
                    ? inst.update_repo
                    : (remote ? remote->repository : std::string{});
                std::string owner, repo;
                bool has_plugin_repo = !repo_source.empty() &&
                                       parse_github_repo_slug(repo_source, owner, repo) &&
                                       !(to_lower_ascii(owner) == to_lower_ascii(kGitHubOwner) &&
                                         to_lower_ascii(repo) == to_lower_ascii(kGitHubRepo));

                bool need_gh_check = has_plugin_repo &&
                    (!remote || remote->download_url.empty() || task.manual ||
                     !is_newer_version(remote->version, inst.version));
                if (need_gh_check) {
                    PluginCatalogEntry gh_ent = remote ? *remote : PluginCatalogEntry{};
                    gh_ent.id = inst.id;
                    if (gh_ent.name.empty()) gh_ent.name = inst.name;
                    if (!remote) gh_ent.trust = PluginTrustLevel::Community;
                    gh_ent.download_url.clear();
                    gh_ent.sha256.clear();
                    gh_ent.size_bytes = 0;

                    std::string gh_err;
                    if (resolve_github_release(owner, repo, inst.asset_pattern, gh_ent, gh_err)) {
                        if (!remote || remote->download_url.empty() ||
                            is_newer_version(gh_ent.version, remote->version)) {
                            remote = std::move(gh_ent);
                        }
                    }
                }

                if (remote && !remote->version.empty() &&
                    is_newer_version(remote->version, inst.version) &&
                    is_compatible_with_host(*remote)) {
                    found_updates[inst.id] = *remote;
                    if (task.auto_download) {
                        to_auto_download.push_back(*remote);
                    }
                }
            }

            {
                std::lock_guard lock(data_mu_);
                available_updates_ = found_updates;
                rebuild_merged_catalog_locked();
            }

            PluginStoreEvent uev;
            uev.kind = PluginStoreEventKind::UpdatesChecked;
            uev.manual = task.manual;
            uev.updates_found = static_cast<int>(found_updates.size());
            uev.message = found_updates.empty()
                ? "Все установленные плагины актуальны"
                : ("Найдено обновлений плагинов: " + std::to_string(found_updates.size()));
            emit(uev);

            for (const auto& upd : to_auto_download) {
                if (cancel_.is_cancelled()) break;
                execute_download(upd, true);
            }
        } else if (task.type == Task::Type::DownloadEntry) {
            execute_download(task.entry, task.is_auto_update);
        } else if (task.type == Task::Type::InstallSource) {
            std::string src = task.source_input;
            if (src.empty()) continue;

            // 1. Check if input matches a plugin ID in the open catalog
            if (auto cat = find_catalog_entry(src)) {
                execute_download(*cat, false);
                continue;
            }

            // 2. If not found yet, refresh registries once and retry ID lookup (for overgrid://install/<id>)
            if (src.find("://") == std::string::npos && src.find('/') == std::string::npos) {
                bool off = false;
                std::string rerr;
                refresh_registries_sync(task.registry_urls, true, off, rerr);
                if (auto cat = find_catalog_entry(src)) {
                    execute_download(*cat, false);
                    continue;
                }
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::OperationFailed;
                ev.plugin_id = src;
                ev.message = off ? "Нет подключения к интернету для поиска плагина «" + src + "»"
                                 : "Плагин «" + src + "» не найден в подключённых реестрах";
                emit(ev);
                continue;
            }

            // 3. Check if input is a GitHub repo (`owner/repo`, `github:owner/repo`, `https://github.com/owner/repo`)
            std::string owner, repo;
            if (parse_github_repo_slug(src, owner, repo)) {
                PluginCatalogEntry ent;
                ent.id = owner + "." + repo;
                ent.name = repo;
                ent.author = owner;
                ent.trust = PluginTrustLevel::Community;
                std::string gerr;
                if (!resolve_github_release(owner, repo, "", ent, gerr)) {
                    PluginStoreEvent ev;
                    ev.kind = PluginStoreEventKind::OperationFailed;
                    ev.plugin_name = owner + "/" + repo;
                    ev.message = gerr;
                    emit(ev);
                    continue;
                }
                execute_download(ent, false);
                continue;
            }

            // 4. Direct HTTP/HTTPS URL to a `.goplugin` or `.zip` archive
            if (src.rfind("https://", 0) == 0 || src.rfind("http://", 0) == 0) {
                PluginCatalogEntry ent;
                ent.id = "direct-url";
                ent.name = "Плагин по URL";
                ent.download_url = src;
                ent.trust = PluginTrustLevel::Community;
                execute_download(ent, false);
                continue;
            }

            PluginStoreEvent ev;
            ev.kind = PluginStoreEventKind::OperationFailed;
            ev.message = "Укажите ID плагина, репозиторий GitHub (owner/repo) или ссылку на .goplugin";
            emit(ev);
        } else if (task.type == Task::Type::SubmitRepo) {
            std::string owner, repo;
            if (!parse_github_repo_slug(task.source_input, owner, repo)) {
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::OperationFailed;
                ev.message = "Укажите корректную ссылку на GitHub (например: https://github.com/owner/repo)";
                emit(ev);
                continue;
            }

            std::string slug = owner + "/" + repo;

            // 1. Pre-check locally that the repo is public & has a .goplugin/.zip in its latest release
            PluginCatalogEntry preview;
            std::string rel_err;
            if (!resolve_github_release(owner, repo, "", preview, rel_err)) {
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::OperationFailed;
                ev.plugin_name = slug;
                ev.message = rel_err;
                emit(ev);
                continue;
            }

            // 2. Ensure we have the latest submitEndpoint from registry.json
            std::string endpoint = submit_endpoint_snapshot();
            if (endpoint.empty()) {
                bool off = false;
                std::string rerr;
                refresh_registries_sync(task.registry_urls, true, off, rerr);
                endpoint = submit_endpoint_snapshot();
            }

            if (endpoint.empty()) {
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::OperationFailed;
                ev.plugin_name = slug;
                ev.message = "Шлюз автопубликации (submitEndpoint) ещё не подключён в registry.json. "
                             "Вы можете развернуть cloudflare-worker/ за 2 минуты или добавить топик overgrid-plugin в репозиторий.";
                emit(ev);
                continue;
            }

            // 3. POST {"repository":"owner/repo"} directly to the serverless submission gateway
            JsonValue payload = JsonValue::Object{};
            payload["repository"] = slug;
            HttpGetOptions opts;
            opts.recv_timeout_ms = 15000;
            auto resp = http_client::post_json(utf8_to_wide(endpoint), payload.dump(false, 0), opts, cancel_);
            if (cancel_.is_cancelled()) break;

            std::string server_msg;
            if (auto parsed = JsonValue::parse(resp.body); parsed && parsed->is_object()) {
                if (auto* m = parsed->find_ci("message"); m && !m->as_string().empty()) server_msg = m->as_string();
                if (server_msg.empty()) {
                    if (auto* e = parsed->find_ci("error"); e && !e->as_string().empty()) server_msg = e->as_string();
                }
            }

            if (resp.ok) {
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::PluginSubmitted;
                ev.plugin_name = slug;
                ev.version = preview.version;
                ev.message = !server_msg.empty()
                    ? server_msg
                    : ("Плагин " + slug + " (" + preview.version + ") отправлен — появится у всех через ~25 сек");
                emit(ev);
            } else {
                PluginStoreEvent ev;
                ev.kind = PluginStoreEventKind::OperationFailed;
                ev.plugin_name = slug;
                ev.message = !server_msg.empty() ? server_msg : resp.error;
                emit(ev);
            }
        }
    }
}

} // namespace overgrid
