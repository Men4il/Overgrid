#include "app.hpp"
#include <windows.h>
#include <objbase.h>
#include <cstring>

namespace {

constexpr const wchar_t* kSingleInstanceMutex = L"Local\\GridOverlay_SingleInstance_Mutex_v2";
constexpr const wchar_t* kActivateEventName   = L"Local\\GridOverlay_ActivateExisting_Event_v2";

overgrid::AppController* g_app = nullptr;

LONG WINAPI crash_guard_filter(EXCEPTION_POINTERS*) {
    // Guarantee every docked user window is restored to its original rect/style on any crash!
    if (g_app) {
        g_app->shutdown_cleanly();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

bool has_safe_mode_flag() {
    if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) return true;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--safe-mode") == 0) {
                found = true;
                break;
            }
        }
        LocalFree(argv);
    }
    return found;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Single-instance check matching v2.5 Mutex & Event names
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kActivateEventName);
        if (ev) {
            SetEvent(ev);
            CloseHandle(ev);
        }
        CloseHandle(mutex);
        return 0;
    }

    HANDLE activate_event = CreateEventW(nullptr, FALSE, FALSE, kActivateEventName);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    SetUnhandledExceptionFilter(&crash_guard_filter);

    int exit_code = 0;
    {
        overgrid::AppController app(hInstance, has_safe_mode_flag(), activate_event);
        g_app = &app;
        if (app.initialize()) {
            exit_code = app.run_message_loop();
        }
        app.shutdown_cleanly();
        g_app = nullptr;
    }

    CoUninitialize();
    if (activate_event) CloseHandle(activate_event);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return exit_code;
}
