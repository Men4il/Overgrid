#pragma once

#include <windows.h>
#include <string>
#include <string_view>

namespace overgrid::uri_protocol {

inline constexpr ULONG_PTR kCopyDataOvergridUri = 0x4F565552u; // 'OVUR'

enum class UriAction {
    None,
    OpenBrowser,
    InstallPluginId,
    InstallSource,
    AddRegistry
};

struct ParsedOvergridUri {
    UriAction action = UriAction::None;
    std::string value;
};

/// Registers `overgrid://` protocol handler under HKCU\Software\Classes\overgrid (no UAC needed).
bool register_current_exe();

/// Parses `overgrid://install/<id>`, `overgrid://install?repo=owner/repo`,
/// `overgrid://install?url=https://...`, `overgrid://registry?add=https://...`, `overgrid://browse`.
ParsedOvergridUri parse(std::string_view uri_utf8);

/// Forwards an `overgrid://` URI to an already-running Overgrid instance via WM_COPYDATA.
bool forward_to_running_instance(std::string_view uri_utf8);

} // namespace overgrid::uri_protocol
