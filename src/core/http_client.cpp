#include "core/http_client.hpp"
#include "core/types.hpp"
#include "core/version.hpp"
#include <winhttp.h>
#include <bcrypt.h>
#include <netlistmgr.h>
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace overgrid {

struct TrackedWinHttpHandle {
    enum class Slot { Session, Conn, Req };

    HttpCancelToken* token = nullptr;
    void** slot = nullptr;
    HINTERNET h = nullptr;

    static void** resolve_slot(HttpCancelToken* tok, Slot s) {
        if (!tok) return nullptr;
        switch (s) {
            case Slot::Session: return &tok->active_session_;
            case Slot::Conn:    return &tok->active_conn_;
            case Slot::Req:     return &tok->active_req_;
        }
        return nullptr;
    }

    TrackedWinHttpHandle() = default;
    TrackedWinHttpHandle(HttpCancelToken* tok, Slot s, HINTERNET handle)
        : token(tok), slot(resolve_slot(tok, s)), h(handle) {
        if (token && slot && h) {
            std::lock_guard lock(token->mu_);
            if (token->is_cancelled()) {
                WinHttpCloseHandle(h);
                h = nullptr;
            } else {
                *slot = h;
            }
        }
    }
    ~TrackedWinHttpHandle() { reset(); }
    TrackedWinHttpHandle(const TrackedWinHttpHandle&) = delete;
    TrackedWinHttpHandle& operator=(const TrackedWinHttpHandle&) = delete;

    void set(HINTERNET handle) {
        reset();
        h = handle;
        if (token && slot && h) {
            std::lock_guard lock(token->mu_);
            if (token->is_cancelled()) {
                WinHttpCloseHandle(h);
                h = nullptr;
            } else {
                *slot = h;
            }
        }
    }

    void reset() {
        HINTERNET to_close = nullptr;
        if (token && slot) {
            std::lock_guard lock(token->mu_);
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

void HttpCancelToken::cancel() {
    cancelled_.store(true, std::memory_order_release);
    HINTERNET req = nullptr;
    HINTERNET conn = nullptr;
    HINTERNET session = nullptr;
    {
        std::lock_guard lock(mu_);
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

namespace {

std::wstring build_user_agent() {
    return L"Overgrid/" + utf8_to_wide(kAppVersion) + L" (Windows)";
}

bool is_proxy_fallback_error(DWORD err) {
    switch (err) {
        case ERROR_WINHTTP_AUTODETECTION_FAILED:
        case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR:
        case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_TIMEOUT:
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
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

std::string query_header_utf8(HINTERNET req, DWORD query_flag) {
    DWORD needed = 0;
    WinHttpQueryHeaders(req, query_flag, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &needed, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0) return {};
    std::wstring buf(needed / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(req, query_flag, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &needed, WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    return wide_to_utf8(buf);
}

HttpGetResult request_string_impl(const std::wstring& url,
                                  const wchar_t* method,
                                  const std::string* body_utf8,
                                  const HttpGetOptions& opts,
                                  HttpCancelToken& cancel,
                                  DWORD access_type,
                                  DWORD* err_out) {
    HttpGetResult res;
    if (err_out) *err_out = 0;
    if (cancel.is_cancelled()) {
        res.cancelled = true;
        res.error = "Отменено";
        return res;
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
        res.error = "Некорректный URL";
        return res;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) {
        res.error = "Поддерживаются только HTTP/HTTPS URL";
        return res;
    }

    std::wstring ua = build_user_agent();
    TrackedWinHttpHandle session(&cancel, TrackedWinHttpHandle::Slot::Session,
                                 WinHttpOpen(ua.c_str(), access_type,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session && access_type == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY && !cancel.is_cancelled()) {
        session.set(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session) {
        res.cancelled = cancel.is_cancelled();
        res.error = res.cancelled ? "Отменено" : "Не удалось инициализировать WinHTTP";
        return res;
    }

    WinHttpSetTimeouts(session.get(), opts.resolve_timeout_ms, opts.connect_timeout_ms,
                       opts.send_timeout_ms, opts.recv_timeout_ms);

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    TrackedWinHttpHandle conn(&cancel, TrackedWinHttpHandle::Slot::Conn,
                              WinHttpConnect(session.get(), host, uc.nPort, 0));
    if (!conn) {
        DWORD err = GetLastError();
        if (err_out) *err_out = err;
        res.cancelled = cancel.is_cancelled();
        res.offline = !res.cancelled && is_network_offline_error(err);
        res.error = res.cancelled ? "Отменено" : ("Ошибка подключения (WinHTTP " + std::to_string(err) + ")");
        return res;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    TrackedWinHttpHandle req(&cancel, TrackedWinHttpHandle::Slot::Req,
                             WinHttpOpenRequest(conn.get(), method, path, nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) {
        res.cancelled = cancel.is_cancelled();
        res.error = res.cancelled ? "Отменено" : "Не удалось создать HTTP-запрос";
        return res;
    }

    std::wstring headers = opts.extra_headers;
    if (!opts.if_none_match_etag.empty()) {
        headers += L"If-None-Match: " + utf8_to_wide(opts.if_none_match_etag) + L"\r\n";
    }
    if (body_utf8 != nullptr) {
        headers += L"Content-Type: application/json; charset=utf-8\r\n";
    }
    // Add each header individually so WINHTTP_ADDREQ_FLAG_REPLACE is strictly MSDN-compliant
    size_t hpos = 0;
    while (hpos < headers.size()) {
        size_t hend = headers.find(L"\r\n", hpos);
        if (hend == std::wstring::npos) hend = headers.size();
        if (hend > hpos) {
            std::wstring single = headers.substr(hpos, hend - hpos) + L"\r\n";
            WinHttpAddRequestHeaders(req.get(), single.c_str(),
                                     static_cast<DWORD>(single.size()),
                                     WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }
        hpos = (hend < headers.size()) ? (hend + 2) : headers.size();
    }

    LPVOID send_ptr = (body_utf8 && !body_utf8->empty())
        ? const_cast<char*>(body_utf8->data())
        : WINHTTP_NO_REQUEST_DATA;
    DWORD send_len = (body_utf8 && !body_utf8->empty())
        ? static_cast<DWORD>(body_utf8->size())
        : 0;

    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            send_ptr, send_len, send_len, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) {
        DWORD err = GetLastError();
        if (err_out) *err_out = err;
        res.cancelled = cancel.is_cancelled();
        res.offline = !res.cancelled && is_network_offline_error(err);
        res.error = res.cancelled ? "Отменено" : ("Нет связи с сервером (код " + std::to_string(err) + ")");
        return res;
    }

    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
    res.status_code = status;
    res.etag = query_header_utf8(req.get(), WINHTTP_QUERY_ETAG);

    if (status == 304) {
        res.ok = true;
        res.not_modified = true;
        return res;
    }

    char buf[8192];
    while (!cancel.is_cancelled()) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.get(), &avail)) break;
        if (avail == 0) break;
        while (avail > 0 && !cancel.is_cancelled()) {
            DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
            DWORD got = 0;
            if (!WinHttpReadData(req.get(), buf, to_read, &got) || got == 0) {
                avail = 0;
                break;
            }
            if (res.body.size() + got > opts.max_bytes) {
                res.error = "Слишком большой ответ сервера";
                return res;
            }
            res.body.append(buf, got);
            avail -= got;
        }
    }

    if (cancel.is_cancelled()) {
        res.cancelled = true;
        res.error = "Отменено";
        return res;
    }
    if (status < 200 || status >= 300) {
        res.error = "Сервер вернул HTTP " + std::to_string(status);
        return res;
    }
    res.ok = true;
    return res;
}

bool download_file_impl(const std::wstring& url,
                        const fs::path& dest_path,
                        HttpCancelToken& cancel,
                        DWORD access_type,
                        uint64_t& bytes_written_out,
                        std::string& error_out,
                        HttpProgressFn on_progress,
                        uint64_t max_bytes,
                        DWORD* err_out) {
    bytes_written_out = 0;
    if (err_out) *err_out = 0;
    if (cancel.is_cancelled()) {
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
        error_out = "Некорректный URL загрузки";
        return false;
    }

    std::wstring ua = build_user_agent();
    TrackedWinHttpHandle session(&cancel, TrackedWinHttpHandle::Slot::Session,
                                 WinHttpOpen(ua.c_str(), access_type,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session && access_type == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY && !cancel.is_cancelled()) {
        session.set(WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session) {
        error_out = cancel.is_cancelled() ? "Загрузка отменена" : "Не удалось инициализировать WinHTTP";
        return false;
    }

    WinHttpSetTimeouts(session.get(), 5000, 8000, 12000, 45000);
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    TrackedWinHttpHandle conn(&cancel, TrackedWinHttpHandle::Slot::Conn,
                              WinHttpConnect(session.get(), host, uc.nPort, 0));
    if (!conn) {
        DWORD err = GetLastError();
        if (err_out) *err_out = err;
        error_out = "Не удалось подключиться к серверу загрузки";
        return false;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    TrackedWinHttpHandle req(&cancel, TrackedWinHttpHandle::Slot::Req,
                             WinHttpOpenRequest(conn.get(), L"GET", path, nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) {
        error_out = "Не удалось открыть запрос загрузки";
        return false;
    }

    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) {
        DWORD err = GetLastError();
        if (err_out) *err_out = err;
        error_out = cancel.is_cancelled() ? "Загрузка отменена" : ("Ошибка при скачивании (код " + std::to_string(err) + ")");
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

    uint64_t total_bytes = 0;
    std::string cl = query_header_utf8(req.get(), WINHTTP_QUERY_CONTENT_LENGTH);
    if (!cl.empty()) {
        try { total_bytes = std::stoull(cl); } catch (...) { total_bytes = 0; }
    }

    std::error_code ec;
    fs::create_directories(dest_path.parent_path(), ec);
    std::ofstream ofs(dest_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        error_out = "Не удалось создать временный файл загрузки";
        return false;
    }

    std::vector<char> buf(65536);
    double last_prog_sec = 0.0;
    if (on_progress) on_progress(0, total_bytes);

    while (!cancel.is_cancelled()) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.get(), &avail)) {
            error_out = cancel.is_cancelled() ? "Загрузка отменена" : "Обрыв соединения при скачивании";
            return false;
        }
        if (avail == 0) break;
        while (avail > 0 && !cancel.is_cancelled()) {
            DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
            DWORD got = 0;
            if (!WinHttpReadData(req.get(), buf.data(), to_read, &got)) {
                error_out = cancel.is_cancelled() ? "Загрузка отменена" : "Ошибка чтения данных";
                return false;
            }
            if (got == 0) {
                avail = 0;
                break;
            }
            if (bytes_written_out + got > max_bytes) {
                error_out = "Размер файла превышает допустимый лимит";
                return false;
            }
            ofs.write(buf.data(), static_cast<std::streamsize>(got));
            if (!ofs) {
                error_out = "Ошибка записи файла на диск";
                return false;
            }
            bytes_written_out += got;
            avail -= got;

            if (on_progress) {
                double now = now_seconds();
                if ((now - last_prog_sec) >= 0.06) {
                    last_prog_sec = now;
                    on_progress(bytes_written_out, total_bytes);
                }
            }
        }
    }

    ofs.flush();
    ofs.close();

    if (cancel.is_cancelled()) {
        error_out = "Загрузка отменена";
        return false;
    }
    if (bytes_written_out == 0) {
        error_out = "Скачанный файл пуст";
        return false;
    }
    if (on_progress) on_progress(bytes_written_out, total_bytes > 0 ? total_bytes : bytes_written_out);
    return true;
}

} // namespace

namespace http_client {

HttpGetResult get_string(const std::wstring& url,
                         const HttpGetOptions& opts,
                         HttpCancelToken& cancel) {
    DWORD err = 0;
    auto res = request_string_impl(url, L"GET", nullptr, opts, cancel, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, &err);
    if (!res.ok && !res.cancelled && is_proxy_fallback_error(err)) {
        HttpGetOptions direct_opts = opts;
        direct_opts.resolve_timeout_ms = std::min(direct_opts.resolve_timeout_ms, 2500);
        direct_opts.connect_timeout_ms = std::min(direct_opts.connect_timeout_ms, 3000);
        res = request_string_impl(url, L"GET", nullptr, direct_opts, cancel, WINHTTP_ACCESS_TYPE_NO_PROXY, &err);
    }
    return res;
}

HttpGetResult post_json(const std::wstring& url,
                        const std::string& json_body,
                        const HttpGetOptions& opts,
                        HttpCancelToken& cancel) {
    DWORD err = 0;
    auto res = request_string_impl(url, L"POST", &json_body, opts, cancel, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, &err);
    if (!res.ok && !res.cancelled && is_proxy_fallback_error(err)) {
        HttpGetOptions direct_opts = opts;
        direct_opts.resolve_timeout_ms = std::min(direct_opts.resolve_timeout_ms, 2500);
        direct_opts.connect_timeout_ms = std::min(direct_opts.connect_timeout_ms, 3000);
        res = request_string_impl(url, L"POST", &json_body, direct_opts, cancel, WINHTTP_ACCESS_TYPE_NO_PROXY, &err);
    }
    return res;
}

bool download_file(const std::wstring& url,
                   const fs::path& dest_path,
                   HttpCancelToken& cancel,
                   uint64_t& bytes_written_out,
                   std::string& error_out,
                   HttpProgressFn on_progress,
                   uint64_t max_bytes) {
    DWORD err = 0;
    if (download_file_impl(url, dest_path, cancel, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                           bytes_written_out, error_out, on_progress, max_bytes, &err)) {
        return true;
    }
    if (!cancel.is_cancelled() && is_proxy_fallback_error(err)) {
        return download_file_impl(url, dest_path, cancel, WINHTTP_ACCESS_TYPE_NO_PROXY,
                                  bytes_written_out, error_out, on_progress, max_bytes, &err);
    }
    return false;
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

} // namespace http_client

} // namespace overgrid
