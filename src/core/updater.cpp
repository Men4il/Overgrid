#include "core/updater.hpp"
#include "core/http_client.hpp"
#include "core/json.hpp"
#include "core/types.hpp"
#include "core/version.hpp"
#include "core/zip_util.hpp"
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

void AutoUpdater::stop() {
    cancel_.cancel();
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
    cancel_.reset();
    worker_ = std::thread([this, manual_check, auto_download] {
        worker_run(manual_check, auto_download);
        busy_.store(false, std::memory_order_release);
    });
    return true;
}

void AutoUpdater::emit(const UpdateEvent& ev) {
    if (on_event_ && !cancel_.is_cancelled()) {
        on_event_(ev);
    }
}

void AutoUpdater::worker_run(bool manual_check, bool auto_download) {
    UpdateEvent ev;
    ev.manual_check = manual_check;
    ev.status = UpdateStatus::Checking;
    emit(ev);

    // Fast offline check (<1ms, zero network traffic) so offline startups never touch WinHTTP/WPAD.
    LocalNetState net_state = query_local_network_state();
    if (net_state == LocalNetState::Disconnected || (!manual_check && net_state != LocalNetState::Internet)) {
        ev.status = UpdateStatus::Offline;
        ev.error_message = "Нет подключения к интернету";
        emit(ev);
        return;
    }
    if (cancel_.is_cancelled()) return;

    std::wstring api_url = L"https://api.github.com/repos/" +
                           utf8_to_wide(kGitHubOwner) + L"/" +
                           utf8_to_wide(kGitHubRepo) + L"/releases/latest";
    HttpGetOptions opts;
    opts.extra_headers = L"Accept: application/vnd.github+json\r\n";
    opts.max_bytes = 2 * 1024 * 1024;
    auto http = http_client::get_string(api_url, opts, cancel_);
    if (cancel_.is_cancelled()) return;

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
    if (!http_client::download_file(utf8_to_wide(asset.download_url), dl_path, cancel_, dl_bytes, dl_err)) {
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
        if (!http_client::compute_file_sha256_hex(dl_path, actual_sha) || actual_sha != asset.expected_sha256) {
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

    DeleteFileW(old_exe.c_str());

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
        MoveFileExW(old_exe.c_str(), cur_exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        out_error = "Не удалось скопировать новую версию (Win32 код " + std::to_string(err) + ")";
        return false;
    }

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
