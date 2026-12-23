#include "core/zip_util.hpp"
#include "core/types.hpp"
#include <windows.h>
#include <filesystem>

namespace fs = std::filesystem;

namespace overgrid::zip_util {

bool extract_zip(const std::wstring& archive_path, const std::wstring& target_dir, std::string& error_out) {
    try {
        fs::create_directories(target_dir);
    } catch (const std::exception& e) {
        error_out = e.what();
        return false;
    }

    // Windows 10 1803+ / Windows 11 ships System32\tar.exe (libarchive) which handles ZIP cleanly
    wchar_t sys_dir[MAX_PATH]{};
    GetSystemDirectoryW(sys_dir, MAX_PATH);
    std::wstring tar_exe = std::wstring(sys_dir) + L"\\tar.exe";
    std::wstring cmd = L"\"" + tar_exe + L"\" -xf \"" + archive_path + L"\" -C \"" + target_dir + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    if (!CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        error_out = "Не удалось запустить системный распаковщик архивов (tar.exe)";
        return false;
    }

    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (exit_code != 0) {
        error_out = "Ошибка распаковки архива (код " + std::to_string(exit_code) + ")";
        return false;
    }
    return true;
}

} // namespace overgrid::zip_util
