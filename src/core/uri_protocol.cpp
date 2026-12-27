#include "core/uri_protocol.hpp"
#include "core/types.hpp"
#include <algorithm>

namespace overgrid::uri_protocol {

namespace {

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::string percent_decode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex_digit(s[i + 1]);
            int lo = hex_digit(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        } else if (s[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string query_param(std::string_view query, std::string_view key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        std::string_view pair = (amp == std::string_view::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        size_t eq = pair.find('=');
        if (eq != std::string_view::npos) {
            std::string k = to_lower_ascii(pair.substr(0, eq));
            if (k == key) {
                return percent_decode(pair.substr(eq + 1));
            }
        }
        if (amp == std::string_view::npos) break;
        pos = amp + 1;
    }
    return {};
}

bool set_reg_sz(HKEY root, const wchar_t* subkey, const wchar_t* name, const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    LONG rc = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

} // namespace

bool register_current_exe() {
    wchar_t exe_buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    std::wstring exe_path(exe_buf, n);

    bool ok = true;
    ok &= set_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\overgrid", nullptr, L"URL:Overgrid Plugin Protocol");
    ok &= set_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\overgrid", L"URL Protocol", L"");
    ok &= set_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\overgrid\\DefaultIcon", nullptr, L"\"" + exe_path + L"\",0");
    ok &= set_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\overgrid\\shell\\open\\command", nullptr,
                     L"\"" + exe_path + L"\" \"%1\"");
    return ok;
}

ParsedOvergridUri parse(std::string_view uri_utf8) {
    ParsedOvergridUri res;
    while (!uri_utf8.empty() && (uri_utf8.front() == ' ' || uri_utf8.front() == '"')) uri_utf8.remove_prefix(1);
    while (!uri_utf8.empty() && (uri_utf8.back() == ' ' || uri_utf8.back() == '"')) uri_utf8.remove_suffix(1);

    if (uri_utf8.size() < 11) return res;
    if (to_lower_ascii(uri_utf8.substr(0, 11)) != "overgrid://") return res;

    std::string_view rest = uri_utf8.substr(11);
    std::string_view path_part = rest;
    std::string_view query_part;
    if (size_t q = rest.find('?'); q != std::string_view::npos) {
        path_part = rest.substr(0, q);
        query_part = rest.substr(q + 1);
    }
    while (!path_part.empty() && path_part.back() == '/') path_part.remove_suffix(1);

    std::string_view host = path_part;
    std::string_view sub;
    if (size_t sl = path_part.find('/'); sl != std::string_view::npos) {
        host = path_part.substr(0, sl);
        sub = path_part.substr(sl + 1);
    }

    std::string action = to_lower_ascii(host);
    if (action == "browse" || action == "plugins" || action == "store" || action == "catalog") {
        res.action = UriAction::OpenBrowser;
        res.value = query_param(query_part, "q");
        return res;
    }

    if (action == "install") {
        std::string url = query_param(query_part, "url");
        if (!url.empty()) {
            res.action = UriAction::InstallSource;
            res.value = std::move(url);
            return res;
        }
        std::string repo = query_param(query_part, "repo");
        if (!repo.empty()) {
            res.action = UriAction::InstallSource;
            res.value = std::move(repo);
            return res;
        }
        std::string id = query_param(query_part, "id");
        if (id.empty() && !sub.empty()) {
            id = percent_decode(sub);
        }
        if (!id.empty()) {
            res.action = UriAction::InstallPluginId;
            res.value = std::move(id);
            return res;
        }
    }

    if (action == "registry") {
        std::string add_url = query_param(query_part, "add");
        if (add_url.empty()) add_url = query_param(query_part, "url");
        if (!add_url.empty()) {
            res.action = UriAction::AddRegistry;
            res.value = std::move(add_url);
            return res;
        }
    }

    return res;
}

bool forward_to_running_instance(std::string_view uri_utf8) {
    if (uri_utf8.empty() || uri_utf8.size() > 2048) return false;
    HWND target = FindWindowW(L"OvergridNativeOverlay", nullptr);
    if (!target) return false;

    COPYDATASTRUCT cds{};
    cds.dwData = kCopyDataOvergridUri;
    cds.cbData = static_cast<DWORD>(uri_utf8.size());
    cds.lpData = const_cast<char*>(uri_utf8.data());
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                               SMTO_ABORTIFHUNG, 3000, &result) != 0;
}

} // namespace overgrid::uri_protocol
