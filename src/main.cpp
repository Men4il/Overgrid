#include "app.hpp"
#include "core/crash_guard.hpp"
#include "core/updater.hpp"
#include "core/uri_protocol.hpp"
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <cstring>
#include <string>

namespace {

constexpr const wchar_t* kSingleInstanceMutex = L"Local\\GridOverlay_SingleInstance_Mutex_v2";
constexpr const wchar_t* kActivateEventName   = L"Local\\GridOverlay_ActivateExisting_Event_v2";

overgrid::AppController* g_app = nullptr;

LONG WINAPI crash_guard_filter(EXCEPTION_POINTERS* ep) {
    // 1. Record exact crash cause (plugin attribution via module, stack unwind, scope, breadcrumb)
    overgrid::crash_guard::handle_unhandled_exception(ep);
    // 2. Guarantee every docked user window is restored to its original rect/style on any crash!
    if (g_app) {
        g_app->shutdown_cleanly(true);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

struct StartupArgs {
    bool safe_mode = false;
    DWORD wait_pid = 0;
    std::string updated_from;
    std::wstring cleanup_dir;
    std::string startup_uri;
};

StartupArgs parse_startup_args() {
    StartupArgs out;
    if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) out.safe_mode = true;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--safe-mode") == 0) {
                out.safe_mode = true;
            } else if (_wcsicmp(argv[i], L"--wait-pid") == 0 && i + 1 < argc) {
                out.wait_pid = static_cast<DWORD>(wcstoul(argv[++i], nullptr, 10));
            } else if (_wcsicmp(argv[i], L"--updated-from") == 0 && i + 1 < argc) {
                out.updated_from = overgrid::wide_to_utf8(argv[++i]);
            } else if (_wcsicmp(argv[i], L"--cleanup-dir") == 0 && i + 1 < argc) {
                out.cleanup_dir = argv[++i];
            } else if (_wcsnicmp(argv[i], L"overgrid://", 11) == 0) {
                out.startup_uri = overgrid::wide_to_utf8(argv[i]);
            }
        }
        LocalFree(argv);
    }
    return out;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    StartupArgs args = parse_startup_args();
    if (args.wait_pid != 0) {
        overgrid::AutoUpdater::wait_for_previous_pid(args.wait_pid);
    }
    if (args.wait_pid != 0 || !args.cleanup_dir.empty() || !args.updated_from.empty()) {
        overgrid::AutoUpdater::cleanup_after_update(args.cleanup_dir);
    }

    // Single-instance check matching v2.5 Mutex & Event names
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!args.startup_uri.empty()) {
            overgrid::uri_protocol::forward_to_running_instance(args.startup_uri);
        } else {
            HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kActivateEventName);
            if (ev) {
                SetEvent(ev);
                CloseHandle(ev);
            }
        }
        CloseHandle(mutex);
        return 0;
    }

    HANDLE activate_event = CreateEventW(nullptr, FALSE, FALSE, kActivateEventName);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    overgrid::crash_guard::initialize();
    SetUnhandledExceptionFilter(&crash_guard_filter);

    int exit_code = 0;
    overgrid::UpdateRelaunchPlan relaunch;
    {
        overgrid::AppController app(hInstance, args.safe_mode, activate_event, args.updated_from, args.startup_uri);
        g_app = &app;
        if (app.initialize()) {
            exit_code = app.run_message_loop();
        }
        relaunch = app.update_relaunch_plan();
        app.shutdown_cleanly(false);
        g_app = nullptr;
    }

    CoUninitialize();
    if (activate_event) CloseHandle(activate_event);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }

    if (relaunch.active && !relaunch.exe_path.empty()) {
        overgrid::AutoUpdater::launch_updated_instance(
            relaunch.exe_path, GetCurrentProcessId(), relaunch.old_version, relaunch.cleanup_dir);
    }
    return exit_code;
}
