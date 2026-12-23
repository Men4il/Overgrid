#pragma once

#include <string>

namespace overgrid::zip_util {

/// Extracts a .zip / .goplugin archive into target_dir using native Windows bsdtar (tar.exe)
/// silently with CREATE_NO_WINDOW (zero external dependencies, full deflate/store support).
bool extract_zip(const std::wstring& archive_path, const std::wstring& target_dir, std::string& error_out);

} // namespace overgrid::zip_util
