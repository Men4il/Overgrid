#include "core/updater.hpp"
#include "core/json.hpp"
#include "core/types.hpp"
#include "core/version.hpp"
#include "core/zip_util.hpp"
#include <winhttp.h>
#include <bcrypt.h>
#include <netlistmgr.h>
#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace overgrid {

SemVer parse_semver(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    if (!s.empty() && (s.front() == 'v' || s.front() == 'V')) s.remove_prefix(1);
    if (s.empty()) return {};

    // Strip pre-release / build suffix (e.g., -beta, +meta)
    size_t cut = s.find_first_of("-+");
    if (cut != std::string_view::npos) s = s.substr(0, cut);

    int parts[4]{ 0, 0, 0, 0 };
    int idx = 0;
    size_t pos = 0;
    bool any_digit = false;

    while (pos < s.size() && idx < 4) {
        size_t dot = s.find('.', pos);
        std::string_view tok = (dot == std::string_view::npos) ? s.substr(pos) : s.substr(pos, dot - pos);
        if (tok.empty()) return {};
        int val = 0;
        for (char c : tok) {
            if (c < '0' || c > '9') return {};
            val = val * 10 + (c - '0');
            if (val > 1000000) return {};
            any_digit = true;
        }
        parts[idx++] = val;
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }

    if (!any_digit) return {};
    return SemVer{ parts[0], parts[1], parts[2], parts[3], true };
}

bool is_newer_version(std::string_view remote_tag, std::string_view current_version) {
    SemVer r = parse_semver(remote_tag);
    SemVer c = parse_semver(current_version);
    if (!r.valid || !c.valid) return false;
    return r > c;
}

namespace {

struct ActiveHttpHandles {
    std::mutex* mu = nullptr;
    void** session_slot = nullptr;
    void** conn_slot = nullptr;
    void** req_slot = nullptr;
};

struct TrackedWinHttp {
    std::mutex* mu = nullptr;
    void** slot = nullptr;
    HINTERNET h = nullptr;

    TrackedWinHttp() = default;
    TrackedWinHttp(std::mutex* m, void** s, HINTERNET handle) : mu(m), slot(s), h(handle) {
        if (mu && slot && h) {
            std::lock_guard lock(*mu);
            *slot = h;
        }
    }
    ~TrackedWinHttp() { reset(); }
    TrackedWinHttp(const TrackedWinHttp&) = delete;
    TrackedWinHttp& operator=(const TrackedWinHttp&) = delete;

    void set(HINTERNET handle) {
        reset();
        h = handle;
        if (mu && slot && h) {
            std::lock_guard lock(*mu);
            *slot = h;
        }
    }

    void reset() {
        HINTERNET to_close = nullptr;
        if (mu && slot) {
            std::lock_guard lock(*mu);
            if (*slot == h && h != nullptr) {
                to_close = h;
                *slot = nullptr;
            }
            h = nullptr;
        } else {
            to_close = h;
            h = nullptr;
        }
        if (to_close) WinHttpCloseHandle(to_close);
    }

    HINTERNET get() const { return h; }
    explicit operator bool() const { return h != nullptr; }
};

std::wstring build_user_agent() {
    return L"Overgrid/" + utf8_to_wide(kAppVersion) + L" (Windows)";
}

enum class LocalNetState {
    Disconnected,
    LocalOnly,
    Internet
};

// Fast (<1ms) local check via Windows Network List Manager (zero network packets).
LocalNetState query_local_network_state() {
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com_inited = SUCCEEDED(hr_com);

    LocalNetState state = LocalNetState::Internet;
    INetworkListManager* nlm = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                                   IID_INetworkListManager, reinterpret_cast<void**>(&nlm))) && nlm) {
        NLM_CONNECTIVITY conn = NLM_CONNECTIVITY_DISCONNECTED;
        if (SUCCEEDED(nlm->GetConnectivity(&conn))) {
            if (conn == NLM_CONNECTIVITY_DISCONNECTED) {
                state = LocalNetState::Disconnected;
            } else if ((conn & (NLM_CONNECTIVITY_IPV4_INTERNET | NLM_CONNECTIVITY_IPV6_INTERNET)) != 0) {
                state = LocalNetState::Internet;
            } else {
                state = LocalNetState::LocalOnly;
            }
        } else {
            VARIANT_BOOL is_conn = VARIANT_TRUE;
            if (SUCCEEDED(nlm->get_IsConnectedToInternet(&is_conn))) {
                state = (is_conn != VARIANT_FALSE) ? LocalNetState::Internet : LocalNetState::Disconnected;
            }
        }
        nlm->Release();
    }

    if (com_inited) CoUninitialize();
    return state;
}

bool is_proxy_autodetect_error(DWORD err) {
    switch (err) {
        case ERROR_WINHTTP_AUTODETECTION_FAILED:
        case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR:
        case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
            return true;
        default:
            return false;
    }
}

bool is_network_offline_error(DWORD err) {
    switch (err) {
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_TIMEOUT:
        case ERROR_WINHTTP_CONNECTION_ERROR:
        case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR:
        case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
        case ERROR_WINHTTP_AUTODETECTION_FAILED:
        case ERROR_WINHTTP_OPERATION_CANCELLED:
        case ERROR_NETWORK_UNREACHABLE:
            return true;
        default:
            return false;
    }
}

struct HttpFetchResult {
    bool ok = false;
    bool offline = false;
    DWORD status_code = 0;
    std::string body;
    std::string error;
};

HttpFetchResult http_get_string_impl(const std::wstring& url,
                                     const std::wstring& extra_headers,
                                     const std::atomic<bool>& cancel_flag,
                                     const ActiveHttpHandles& tracker,
                                     DWORD access_type,
                                     int recv_timeout_ms,
                                     DWORD* last_winhttp_err_out) {
    HttpFetchResult res;
    if (last_winhttp_err_out) *last_winhttp_err_out = 0;
    if (cancel_flag.load(std::memory_order_acquire)) {
        res.error = "Отменено";
        return res;
    }

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        res.error = "Некорректный URL обновления";
        return res;
    }

    std::wstring ua = build_user_agent();
    TrackedWinHttp session(tracker.mu, tracker.session_slot,
                           WinHttpOpen(ua.c_str(), access_type,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session && access_type == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY) {
        session.set(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session) {
        res.error = "Не удалось инициализировать WinHTTP";
        return res;
    }

    WinHttpSetTimeouts(session.get(), 3000, 4000, 6000, recv_timeout_ms);

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    TrackedWinHttp conn(tracker.mu, tracker.conn_slot, WinHttpConnect(session.get(), host, uc.nPort, 0));
    if (!conn) {
        DWORD err = GetLastError();
        if (last_winhttp_err_out) *last_winhttp_err_out = err;
        res.offline = is_network_offline_error(err);
        res.error = "Ошибка подключения (WinHTTP " + std::to_string(err) + ")";
        return res;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    TrackedWinHttp req(tracker.mu, tracker.req_slot,
                       WinHttpOpenRequest(conn.get(), L"GET", path, nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) {
        res.error = "Не удалось создать HTTP-запрос";
        return res;
    }

    if (!extra_headers.empty()) {
        WinHttpAddRequestHeaders(req.get(), extra_headers.c_str(),
                                 static_cast<DWORD>(extra_headers.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) {
        DWORD err = GetLastError();
        if (last_winhttp_err_out) *last_winhttp_err_out = err;
        res.offline = is_network_offline_error(err);
        res.error = "Нет связи с GitHub (код " + std::to_string(err) + ")";
        return res;
    }

    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
    res.status_code = status;

    constexpr size_t kMaxApiBytes = 2 * 1024 * 1024;
    char buf[8192];
    while (!cancel_flag.load(std::memory_order_acquire)) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.get(), &avail)) break;
        if (avail == 0) break;
        while (avail > 0 && !cancel_flag.load(std::memory_order_acquire)) {
            DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
            DWORD got = 0;
            if (!WinHttpReadData(req.get(), buf, to_read, &got) || got == 0) {
                avail = 0;
                break;
            }
            if (res.body.size() + got > kMaxApiBytes) {
                res.error = "Слишком большой ответ GitHub API";
                return res;
            }
            res.body.append(buf, got);
            avail -= got;
        }
    }

    if (cancel_flag.load(std::memory_order_acquire)) {
        res.error = "Отменено";
        return res;
    }
    if (status != 200) {
        res.error = "GitHub вернул HTTP " + std::to_string(status);
        return res;
    }
    res.ok = true;
    return res;
}

HttpFetchResult http_get_string(const std::wstring& url,
                                const std::wstring& extra_headers,
                                const std::atomic<bool>& cancel_flag,
                                const ActiveHttpHandles& tracker,
                                int recv_timeout_ms = 10000) {
    DWORD err = 0;
    auto res = http_get_string_impl(url, extra_headers, cancel_flag, tracker,
                                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, recv_timeout_ms, &err);
    if (!res.ok && !cancel_flag.load(std::memory_order_acquire) && is_proxy_autodetect_error(err)) {
        res = http_get_string_impl(url, extra_headers, cancel_flag, tracker,
                                   WINHTTP_ACCESS_TYPE_NO_PROXY, recv_timeout_ms, &err);
    }
    return res;
}

bool http_download_file(const std::wstring& url,
                        const fs::path& dest_path,
                        const std::atomic<bool>& cancel_flag,
                        const ActiveHttpHandles& tracker,
                        uint64_t& bytes_written_out,
                        std::string& error_out) {
    bytes_written_out = 0;
    if (cancel_flag.load(std::memory_order_acquire)) {
        error_out = "Загрузка отменена";
        return false;
    }

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[4096]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        error_out = "Некорректный URL файла обновления";
        return false;
    }

    std::wstring ua = build_user_agent();
    TrackedWinHttp session(tracker.mu, tracker.session_slot,
                           WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        session.set(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session) {
        error_out = "Не удалось инициализировать WinHTTP";
        return false;
    }

    WinHttpSetTimeouts(session.get(), 5000, 8000, 12000, 45000);
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    TrackedWinHttp conn(tracker.mu, tracker.conn_slot, WinHttpConnect(session.get(), host, uc.nPort, 0));
    if (!conn) {
        error_out = "Не удалось подключиться к серверу загрузки";
        return false;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    TrackedWinHttp req(tracker.mu, tracker.req_slot,
                       WinHttpOpenRequest(conn.get(), L"GET", path, nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) {
        error_out = "Не удалось открыть запрос загрузки";
        return false;
    }

    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) {
        error_out = "Ошибка при скачивании обновления (код " + std::to_string(GetLastError()) + ")";
        return false;
    }

    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        error_out = "Сервер загрузки вернул HTTP " + std::to_string(status);
        return false;
    }

    std::error_code ec;
    fs::create_directories(dest_path.parent_path(), ec);
    std::ofstream ofs(dest_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        error_out = "Не удалось создать временный файл обновления";
        return false;
    }

    constexpr uint64_t kMaxAssetBytes = 128ull * 1024ull * 1024ull;
    std::vector<char> buf(65536);
    while (!cancel_flag.load(std::memory_order_acquire)) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.get(), &avail)) {
            error_out = "Обрыв соединения при скачивании";
            return false;
        }
        if (avail == 0) break;
        while (avail > 0 && !cancel_flag.load(std::memory_order_acquire)) {
            DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
            DWORD got = 0;
            if (!WinHttpReadData(req.get(), buf.data(), to_read, &got)) {
                error_out = "Ошибка чтения данных обновления";
                return false;
            }
            if (got == 0) {
                avail = 0;
                break;
            }
            if (bytes_written_out + got > kMaxAssetBytes) {
                error_out = "Файл обновления превышает допустимый размер";
                return false;
            }
            ofs.write(buf.data(), static_cast<std::streamsize>(got));
            if (!ofs) {
                error_out = "Ошибка записи файла обновления на диск";
                return false;
            }
            bytes_written_out += got;
            avail -= got;
        }
    }

    ofs.flush();
    ofs.close();

    if (cancel_flag.load(std::memory_order_acquire)) {
        error_out = "Загрузка отменена";
        return false;
    }
    if (bytes_written_out == 0) {
        error_out = "Скачанный файл обновления пуст";
        return false;
    }
    return true;
}

bool compute_file_sha256_hex(const fs::path& file_path, std::string& hex_out) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;

    DWORD obj_len = 0, cb_data = 0, hash_len = 0;
    bool ok = false;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&obj_len), sizeof(obj_len), &cb_data, 0) >= 0 &&
        BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hash_len), sizeof(hash_len), &cb_data, 0) >= 0 &&
        hash_len == 32) {
        std::vector<UCHAR> hash_obj(obj_len);
        std::vector<UCHAR> digest(hash_len);
        if (BCryptCreateHash(alg, &hash, hash_obj.data(), obj_len, nullptr, 0, 0) >= 0) {
            std::ifstream ifs(file_path, std::ios::binary);
            if (ifs) {
                std::vector<char> buf(65536);
                ok = true;
                while (ifs) {
                    ifs.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                    std::streamsize got = ifs.gcount();
                    if (got > 0) {
                        if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) < 0) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok && BCryptFinishHash(hash, digest.data(), hash_len, 0) >= 0) {
                    hex_out.clear();
                    hex_out.reserve(64);
                    static constexpr char kHex[] = "0123456789abcdef";
                    for (UCHAR b : digest) {
                        hex_out.push_back(kHex[(b >> 4) & 0xF]);
                        hex_out.push_back(kHex[b & 0xF]);
                    }
                } else {
                    ok = false;
                }
            }
        }
    }

    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool is_valid_pe_executable(const fs::path& exe_path) {
    std::error_code ec;
    auto sz = fs::file_size(exe_path, ec);
    if (ec || sz < 65536) return false;
    std::ifstream ifs(exe_path, std::ios::binary);
    if (!ifs) return false;
    char hdr[2]{};
    ifs.read(hdr, 2);
    return ifs.gcount() == 2 && hdr[0] == 'M' && hdr[1] == 'Z';
}

std::wstring sanitize_tag_for_path(std::string_view tag) {
    std::wstring out;
    for (char c : tag) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            c == '.' || c == '-' || c == '_') {
            out.push_back(static_cast<wchar_t>(c));
        }
    }
    if (out.empty()) out = L"latest";
    return out;
}

fs::path find_extracted_exe(const fs::path& staged_dir) {
    fs::path direct = staged_dir / L"GridOverlay.exe";
    if (fs::exists(direct) && fs::is_regular_file(direct)) return direct;

    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(staged_dir, ec)) {
        if (entry.is_directory()) {
            fs::path nested = entry.path() / L"GridOverlay.exe";
            if (fs::exists(nested) && fs::is_regular_file(nested)) return nested;
        }
    }
    return {};
}

struct SelectedAsset {
    std::string name;
    std::string download_url;
    std::string expected_sha256;
    uint64_t expected_size = 0;
    bool is_zip = false;
};

bool select_release_asset(const JsonValue& release_obj, SelectedAsset& out) {
    auto* assets = release_obj.find_ci("assets");
    if (!assets || !assets->is_array()) return false;

    int best_score = -1;
    for (const auto& item : assets->as_array()) {
        if (!item.is_object()) continue;
        auto* name_v = item.find_ci("name");
        auto* url_v = item.find_ci("browser_download_url");
        if (!name_v || !url_v || !name_v->is_string() || !url_v->is_string()) continue;

        std::string name = name_v->as_string();
        std::string url = url_v->as_string();
        if (name.empty() || url.empty()) continue;

        std::string low = to_lower_ascii(name);
        int score = -1;
        bool is_zip = false;
        if (low.ends_with(".zip")) {
            is_zip = true;
            score = 10;
            if (low.find("native") != std::string::npos) score += 20;
            if (low.find("win-x64") != std::string::npos || low.find("x64") != std::string::npos) score += 20;
            if (low.find("gridoverlay") != std::string::npos || low.find("overgrid") != std::string::npos) score += 10;
        } else if (low.ends_with(".exe")) {
            score = 5;
            if (low.find("gridoverlay") != std::string::npos || low.find("overgrid") != std::string::npos) score += 5;
        }

        if (score > best_score) {
            best_score = score;
            out.name = name;
            out.download_url = url;
            out.is_zip = is_zip;
            out.expected_size = 0;
            out.expected_sha256.clear();
            if (auto* sz = item.find_ci("size"); sz && sz->is_number()) {
                double d = sz->as_double(0.0);
                if (d > 0.0) out.expected_size = static_cast<uint64_t>(d);
            }
            if (auto* dig = item.find_ci("digest"); dig && dig->is_string()) {
                std::string ds = to_lower_ascii(dig->as_string());
                if (ds.rfind("sha256:", 0) == 0 && ds.size() == 7 + 64) {
                    out.expected_sha256 = ds.substr(7);
                }
            }
        }
    }
    return best_score >= 0;
}

} // namespace

AutoUpdater::AutoUpdater(EventCallback on_event)
    : on_event_(std::move(on_event)) {}

AutoUpdater::~AutoUpdater() {
    stop();
}

void AutoUpdater::abort_active_http() {
    HINTERNET req = nullptr;
    HINTERNET conn = nullptr;
    HINTERNET session = nullptr;
    {
        std::lock_guard lock(http_mu_);
        req = static_cast<HINTERNET>(active_req_);
        active_req_ = nullptr;
        conn = static_cast<HINTERNET>(active_conn_);
        active_conn_ = nullptr;
        session = static_cast<HINTERNET>(active_session_);
        active_session_ = nullptr;
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    if (session) WinHttpCloseHandle(session);
}

void AutoUpdater::stop() {
    cancel_.store(true, std::memory_order_release);
    abort_active_http();
    std::lock_guard lock(thread_mu_);
    if (worker_.joinable()) worker_.join();
    busy_.store(false, std::memory_order_release);
}

bool AutoUpdater::check_async(bool manual_check, bool auto_download) {
    bool expected = false;
    if (!busy_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return false;
    }

    std::lock_guard lock(thread_mu_);
    if (worker_.joinable()) worker_.join();
    cancel_.store(false, std::memory_order_release);
    worker_ = std::thread([this, manual_check, auto_download] {
        worker_run(manual_check, auto_download);
        busy_.store(false, std::memory_order_release);
    });
    return true;
}

void AutoUpdater::emit(const UpdateEvent& ev) {
    if (on_event_ && !cancel_.load(std::memory_order_acquire)) {
        on_event_(ev);
    }
}

void AutoUpdater::worker_run(bool manual_check, bool auto_download) {
    UpdateEvent ev;
    ev.manual_check = manual_check;
    ev.status = UpdateStatus::Checking;
    emit(ev);

    // Fast offline check (<1ms, zero network traffic) so offline startups never touch WinHTTP/WPAD.
    // On manual checks we still allow LocalOnly (for unusual VPN/tunnel adapters), skipping only true Disconnected.
    LocalNetState net_state = query_local_network_state();
    if (net_state == LocalNetState::Disconnected || (!manual_check && net_state != LocalNetState::Internet)) {
        ev.status = UpdateStatus::Offline;
        ev.error_message = "Нет подключения к интернету";
        emit(ev);
        return;
    }
    if (cancel_.load(std::memory_order_acquire)) return;

    ActiveHttpHandles tracker{ &http_mu_, &active_session_, &active_conn_, &active_req_ };

    std::wstring api_url = L"https://api.github.com/repos/" +
                           utf8_to_wide(kGitHubOwner) + L"/" +
                           utf8_to_wide(kGitHubRepo) + L"/releases/latest";
    auto http = http_get_string(api_url, L"Accept: application/vnd.github+json\r\n", cancel_, tracker);
    if (cancel_.load(std::memory_order_acquire)) return;

    if (!http.ok) {
        ev.status = http.offline ? UpdateStatus::Offline : UpdateStatus::Failed;
        ev.error_message = http.error;
        emit(ev);
        return;
    }

    auto parsed = JsonValue::parse(http.body);
    if (!parsed || !parsed->is_object()) {
        ev.status = UpdateStatus::Failed;
        ev.error_message = "Не удалось разобрать ответ GitHub Releases";
        emit(ev);
        return;
    }

    const auto& root = *parsed;
    if (auto* dr = root.find_ci("draft"); dr && dr->as_bool(false)) {
        ev.status = UpdateStatus::UpToDate;
        emit(ev);
        return;
    }
    if (auto* pre = root.find_ci("prerelease"); pre && pre->as_bool(false)) {
        ev.status = UpdateStatus::UpToDate;
        emit(ev);
        return;
    }

    std::string tag;
    if (auto* t = root.find_ci("tag_name")) tag = t->as_string();
    std::string rel_name;
    if (auto* n = root.find_ci("name")) rel_name = n->as_string();

    if (tag.empty() || !is_newer_version(tag, kAppVersion)) {
        ev.status = UpdateStatus::UpToDate;
        ev.latest_version = tag;
        ev.release_name = rel_name;
        emit(ev);
        return;
    }

    ev.latest_version = tag;
    ev.release_name = rel_name;

    if (!auto_download) {
        ev.status = UpdateStatus::UpToDate;
        emit(ev);
        return;
    }

    SelectedAsset asset;
    if (!select_release_asset(root, asset)) {
        ev.status = UpdateStatus::Failed;
        ev.error_message = "В релизе " + tag + " не найден архив для Windows x64";
        emit(ev);
        return;
    }

    ev.status = UpdateStatus::Downloading;
    emit(ev);

    std::error_code ec;
    fs::path temp_root = fs::temp_directory_path(ec) /
                         (L"OvergridUpdate_" + sanitize_tag_for_path(tag) + L"_" + std::to_wstring(GetTickCount64()));
    fs::path dl_path = temp_root / utf8_to_wide(asset.name);
    fs::path staged_dir = temp_root / L"staged";

    uint64_t dl_bytes = 0;
    std::string dl_err;
    if (!http_download_file(utf8_to_wide(asset.download_url), dl_path, cancel_, tracker, dl_bytes, dl_err)) {
        fs::remove_all(temp_root, ec);
        ev.status = UpdateStatus::Failed;
        ev.error_message = dl_err;
        emit(ev);
        return;
    }

    if (asset.expected_size > 0 && dl_bytes != asset.expected_size) {
        fs::remove_all(temp_root, ec);
        ev.status = UpdateStatus::Failed;
        ev.error_message = "Размер скачанного обновления не совпадает с релизом";
        emit(ev);
        return;
    }

    if (!asset.expected_sha256.empty()) {
        std::string actual_sha;
        if (!compute_file_sha256_hex(dl_path, actual_sha) || actual_sha != asset.expected_sha256) {
            fs::remove_all(temp_root, ec);
            ev.status = UpdateStatus::Failed;
            ev.error_message = "Проверка контрольной суммы SHA-256 обновления не пройдена";
            emit(ev);
            return;
        }
    }

    fs::path staged_exe;
    if (asset.is_zip) {
        std::string zip_err;
        if (!zip_util::extract_zip(dl_path.wstring(), staged_dir.wstring(), zip_err)) {
            fs::remove_all(temp_root, ec);
            ev.status = UpdateStatus::Failed;
            ev.error_message = "Ошибка распаковки обновления: " + zip_err;
            emit(ev);
            return;
        }
        staged_exe = find_extracted_exe(staged_dir);
    } else {
        fs::create_directories(staged_dir, ec);
        staged_exe = staged_dir / L"GridOverlay.exe";
        fs::copy_file(dl_path, staged_exe, fs::copy_options::overwrite_existing, ec);
    }

    if (staged_exe.empty() || !is_valid_pe_executable(staged_exe)) {
        fs::remove_all(temp_root, ec);
        ev.status = UpdateStatus::Failed;
        ev.error_message = "В архиве обновления не найден корректный GridOverlay.exe";
        emit(ev);
        return;
    }

    ev.status = UpdateStatus::ReadyToRestart;
    ev.staged_exe_path = staged_exe.wstring();
    ev.staged_dir = staged_exe.parent_path().wstring();
    ev.temp_root_dir = temp_root.wstring();
    emit(ev);
}

bool AutoUpdater::apply_staged_update(const std::wstring& staged_exe,
                                      const std::wstring& staged_dir,
                                      std::wstring& out_exe_path,
                                      std::string& out_error) {
    wchar_t cur_exe_buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, cur_exe_buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        out_error = "Не удалось определить путь к текущему exe";
        return false;
    }

    fs::path cur_exe(cur_exe_buf);
    fs::path exe_dir = cur_exe.parent_path();
    fs::path old_exe = cur_exe;
    old_exe += L".old";

    // Remove any leftover .old executable from a previous update
    DeleteFileW(old_exe.c_str());

    // On Windows, a running executable can be renamed in place if we have write permission
    if (!MoveFileExW(cur_exe.c_str(), old_exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            out_error = "Нет прав записи в папку приложения для автообновления";
        } else {
            out_error = "Не удалось заменить текущий файл (Win32 код " + std::to_string(err) + ")";
        }
        return false;
    }

    if (!CopyFileW(staged_exe.c_str(), cur_exe.c_str(), FALSE)) {
        DWORD err = GetLastError();
        // Roll back immediately so the installation stays intact!
        MoveFileExW(old_exe.c_str(), cur_exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        out_error = "Не удалось скопировать новую версию (Win32 код " + std::to_string(err) + ")";
        return false;
    }

    // Best-effort update of portable companion files (README.txt, SDK/overgrid_plugin_sdk.h)
    std::error_code ec;
    fs::path src_dir(staged_dir);
    if (fs::exists(src_dir / L"README.txt", ec)) {
        fs::copy_file(src_dir / L"README.txt", exe_dir / L"README.txt", fs::copy_options::overwrite_existing, ec);
    }
    if (fs::exists(src_dir / L"SDK" / L"overgrid_plugin_sdk.h", ec)) {
        fs::create_directories(exe_dir / L"SDK", ec);
        fs::copy_file(src_dir / L"SDK" / L"overgrid_plugin_sdk.h",
                      exe_dir / L"SDK" / L"overgrid_plugin_sdk.h",
                      fs::copy_options::overwrite_existing, ec);
    }

    out_exe_path = cur_exe.wstring();
    return true;
}

bool AutoUpdater::launch_updated_instance(const std::wstring& exe_path,
                                          DWORD wait_pid,
                                          const std::string& old_version,
                                          const std::wstring& cleanup_dir) {
    std::wstring cmd = L"\"" + exe_path + L"\" --wait-pid " + std::to_wstring(wait_pid) +
                       L" --updated-from \"" + utf8_to_wide(old_version) + L"\"";
    if (!cleanup_dir.empty()) {
        cmd += L" --cleanup-dir \"" + cleanup_dir + L"\"";
    }

    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe_path.c_str(), cmd_buf.data(), nullptr, nullptr, FALSE,
                        0, nullptr, fs::path(exe_path).parent_path().c_str(), &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void AutoUpdater::wait_for_previous_pid(DWORD pid) {
    if (pid == 0 || pid == GetCurrentProcessId()) return;
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (proc) {
        WaitForSingleObject(proc, 10000);
        CloseHandle(proc);
    }
}

void AutoUpdater::cleanup_after_update(const std::wstring& cleanup_dir) {
    // 1. Delete <current_exe>.old (retry briefly while OS releases old image handle)
    wchar_t cur_exe_buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, cur_exe_buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring old_exe = std::wstring(cur_exe_buf) + L".old";
        for (int i = 0; i < 20; ++i) {
            if (DeleteFileW(old_exe.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
                break;
            }
            Sleep(50);
        }
    }

    // 2. Delete temporary staging directory only if it resides safely inside %TEMP%\OvergridUpdate_*
    if (!cleanup_dir.empty()) {
        std::error_code ec;
        fs::path target = fs::weakly_canonical(fs::path(cleanup_dir), ec);
        fs::path temp_root = fs::weakly_canonical(fs::temp_directory_path(ec), ec);
        if (!ec && !target.empty() && !temp_root.empty()) {
            std::wstring fname = target.filename().wstring();
            std::wstring t_str = target.wstring();
            std::wstring tmp_str = temp_root.wstring();
            if (fname.rfind(L"OvergridUpdate_", 0) == 0 &&
                t_str.size() > tmp_str.size() &&
                _wcsnicmp(t_str.c_str(), tmp_str.c_str(), tmp_str.size()) == 0) {
                fs::remove_all(target, ec);
            }
        }
    }
}

} // namespace overgrid
