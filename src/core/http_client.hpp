#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace overgrid {

enum class LocalNetState {
    Disconnected,
    LocalOnly,
    Internet
};

/// Fast (<1ms, zero network packets) local check via Windows Network List Manager.
LocalNetState query_local_network_state();

/// Thread-safe cancellation token that also tracks active WinHTTP handles so cancel()
/// immediately aborts any blocking WinHttpSendRequest / WinHttpReceiveResponse / WinHttpReadData.
class HttpCancelToken {
public:
    HttpCancelToken() = default;
    ~HttpCancelToken() = default;
    HttpCancelToken(const HttpCancelToken&) = delete;
    HttpCancelToken& operator=(const HttpCancelToken&) = delete;

    void reset() {
        cancelled_.store(false, std::memory_order_release);
    }

    void cancel();

    bool is_cancelled() const {
        return cancelled_.load(std::memory_order_acquire);
    }

private:
    friend struct TrackedWinHttpHandle;
    std::atomic<bool> cancelled_{ false };
    std::mutex mu_;
    void* active_session_ = nullptr;
    void* active_conn_ = nullptr;
    void* active_req_ = nullptr;
};

struct HttpGetOptions {
    std::wstring extra_headers;
    std::string if_none_match_etag;
    int resolve_timeout_ms = 3000;
    int connect_timeout_ms = 4000;
    int send_timeout_ms = 6000;
    int recv_timeout_ms = 10000;
    size_t max_bytes = 4 * 1024 * 1024;
};

struct HttpGetResult {
    bool ok = false;
    bool not_modified = false; // HTTP 304
    bool offline = false;
    bool cancelled = false;
    DWORD status_code = 0;
    std::string etag;
    std::string body;
    std::string error;
};

using HttpProgressFn = std::function<void(uint64_t downloaded_bytes, uint64_t total_bytes)>;

namespace http_client {

/// Performs a cancellable HTTP/HTTPS GET with automatic proxy fallback and optional ETag validation.
HttpGetResult get_string(const std::wstring& url,
                         const HttpGetOptions& opts,
                         HttpCancelToken& cancel);

/// Performs a cancellable HTTP/HTTPS POST with a UTF-8 JSON body and automatic proxy fallback.
HttpGetResult post_json(const std::wstring& url,
                        const std::string& json_body,
                        const HttpGetOptions& opts,
                        HttpCancelToken& cancel);

/// Streams an HTTP/HTTPS file directly to disk with optional progress callback and cancellation.
bool download_file(const std::wstring& url,
                   const std::filesystem::path& dest_path,
                   HttpCancelToken& cancel,
                   uint64_t& bytes_written_out,
                   std::string& error_out,
                   HttpProgressFn on_progress = nullptr,
                   uint64_t max_bytes = 128ull * 1024ull * 1024ull);

/// Computes lowercase hex SHA-256 digest of a file using Windows CNG (BCrypt).
bool compute_file_sha256_hex(const std::filesystem::path& file_path, std::string& hex_out);

} // namespace http_client

} // namespace overgrid
