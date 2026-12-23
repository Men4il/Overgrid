#include "dock/window_enumerator.hpp"
#include "core/types.hpp"
#include <dwmapi.h>
#include <psapi.h>
#include <algorithm>
#include <filesystem>

namespace overgrid::window_enumerator {

namespace {

bool is_excluded_class(const std::wstring& cls) {
    static const wchar_t* const kExcluded[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Windows.UI.Core.CoreWindow",
        L"NotifyIconOverflowWindow"
    };
    for (const wchar_t* e : kExcluded) {
        if (_wcsicmp(cls.c_str(), e) == 0) return true;
    }
    return false;
}

std::string get_process_name(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    wchar_t buf[MAX_PATH]{};
    DWORD sz = MAX_PATH;
    std::string out;
    if (QueryFullProcessImageNameW(h, 0, buf, &sz)) {
        out = wide_to_utf8(std::filesystem::path(buf).stem().wstring());
    }
    CloseHandle(h);
    return out;
}

} // namespace

std::optional<WindowInfo> try_get_window_info(HWND hwnd, const std::unordered_set<HWND>* exclude) {
    if (!hwnd || !IsWindow(hwnd)) return std::nullopt;
    if (HWND root = GetAncestor(hwnd, GA_ROOT)) hwnd = root;

    if (hwnd == GetShellWindow()) return std::nullopt;
    if (exclude && exclude->contains(hwnd)) return std::nullopt;
    if (!IsWindowVisible(hwnd)) return std::nullopt;

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) != 0) return std::nullopt;

    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, 128) > 0 && is_excluded_class(cls)) return std::nullopt;

    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0)
        return std::nullopt;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return std::nullopt;

    int len = GetWindowTextLengthW(hwnd);
    std::string title;
    if (len > 0) {
        std::wstring buf(static_cast<size_t>(len + 1), L'\0');
        int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
        buf.resize(static_cast<size_t>(std::max(0, copied)));
        title = wide_to_utf8(buf);
        while (!title.empty() && (title.front() == ' ' || title.front() == '\t')) title.erase(title.begin());
        while (!title.empty() && (title.back() == ' ' || title.back() == '\t')) title.pop_back();
    }

    std::string proc = get_process_name(pid);
    if (title.empty()) {
        if (proc.empty()) return std::nullopt;
        title = proc;
    }

    return WindowInfo{ hwnd, std::move(title), std::move(proc), pid };
}

std::vector<WindowInfo> get_open_windows(const std::unordered_set<HWND>* exclude) {
    struct Ctx {
        std::vector<WindowInfo>* out;
        const std::unordered_set<HWND>* exclude;
        HWND shell;
        DWORD self_pid;
    };

    std::vector<WindowInfo> results;
    Ctx ctx{ &results, exclude, GetShellWindow(), GetCurrentProcessId() };

    EnumWindows([](HWND hwnd, LPARAM lparam) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lparam);
        if (hwnd == c->shell) return TRUE;
        if (c->exclude && c->exclude->contains(hwnd)) return TRUE;
        if (!IsWindowVisible(hwnd)) return TRUE;

        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) != 0) return TRUE;

        int cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0)
            return TRUE;

        int len = GetWindowTextLengthW(hwnd);
        if (len <= 0) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == c->self_pid) return TRUE;

        wchar_t cls[128]{};
        if (GetClassNameW(hwnd, cls, 128) > 0 && is_excluded_class(cls)) return TRUE;

        std::wstring buf(static_cast<size_t>(len + 1), L'\0');
        int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
        buf.resize(static_cast<size_t>(std::max(0, copied)));
        std::string title = wide_to_utf8(buf);
        while (!title.empty() && (title.front() == ' ' || title.front() == '\t')) title.erase(title.begin());
        while (!title.empty() && (title.back() == ' ' || title.back() == '\t')) title.pop_back();
        if (title.empty()) return TRUE;

        c->out->push_back(WindowInfo{ hwnd, std::move(title), get_process_name(pid), pid });
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    std::sort(results.begin(), results.end(), [](const WindowInfo& a, const WindowInfo& b) {
        auto pa = to_lower_ascii(a.process_name);
        auto pb = to_lower_ascii(b.process_name);
        if (pa != pb) return pa < pb;
        return to_lower_ascii(a.title) < to_lower_ascii(b.title);
    });
    return results;
}

} // namespace overgrid::window_enumerator
