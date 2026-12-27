cmake_minimum_required(VERSION 3.24)
project(OvergridNative VERSION 3.1.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8 /W3 /permissive- /Zc:__cplusplus /EHsc /bigobj)
    add_compile_definitions(
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
    # Static CRT for true zero-dependency portable release builds
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Main native executable (keeps GridOverlay.exe name for drop-in compatibility)
add_executable(GridOverlay WIN32
    src/main.cpp
    src/app.cpp
    src/resources.rc
    src/app.manifest
    src/core/json.cpp
    src/core/models.cpp
    src/core/config_store.cpp
    src/core/crash_guard.cpp
    src/core/http_client.cpp
    src/core/updater.cpp
    src/core/uri_protocol.cpp
    src/core/monitor_cache.cpp
    src/core/theme.cpp
    src/core/zip_util.cpp
    src/render/gpu_context.cpp
    src/render/dcomp_window.cpp
    src/render/ui_draw.cpp
    src/dock/window_enumerator.cpp
    src/dock/dwm_thumbnail.cpp
    src/dock/window_dock_manager.cpp
    src/dock/global_input_hook.cpp
    src/widgets/core_audio.cpp
    src/widgets/builtin_widgets.cpp
    src/plugins/hook_pipeline.cpp
    src/plugins/plugin_manager.cpp
    src/plugins/plugin_store.cpp
    src/ui/toast_window.cpp
    src/ui/tile_chrome_window.cpp
    src/ui/widget_tile_window.cpp
    src/ui/dock_bar_window.cpp
    src/ui/popups.cpp
    src/ui/overlay_window.cpp
)

target_include_directories(GridOverlay PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk
)

target_compile_definitions(GridOverlay PRIVATE
    OVERGRID_VERSION_STR="${PROJECT_VERSION}"
)

target_link_libraries(GridOverlay PRIVATE
    d3d11
    dxgi
    d2d1
    dwrite
    dcomp
    dwmapi
    ole32
    oleaut32
    uuid
    shell32
    shlwapi
    comdlg32
    comctl32
    winmm
    uxtheme
    psapi
    gdi32
    user32
    advapi32
    winhttp
    bcrypt
)

if(MSVC)
    target_compile_options(GridOverlay PRIVATE
        $<$<CONFIG:Release>:/GL /Gy>
    )
    target_link_options(GridOverlay PRIVATE
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    )
endif()
