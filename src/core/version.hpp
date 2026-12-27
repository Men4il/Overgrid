#pragma once

#ifndef OVERGRID_VERSION_STR
#define OVERGRID_VERSION_STR "3.2.0"
#endif

namespace overgrid {

inline constexpr const char* kAppVersion = OVERGRID_VERSION_STR;
inline constexpr const char* kGitHubOwner = "Men4il";
inline constexpr const char* kGitHubRepo  = "Overgrid";
inline constexpr const char* kDefaultPluginRegistryUrl =
    "https://men4il.github.io/Overgrid/registry/registry.json";
inline constexpr const char* kFallbackPluginRegistryUrl =
    "https://raw.githubusercontent.com/Men4il/Overgrid/master/docs/registry/registry.json";

} // namespace overgrid
