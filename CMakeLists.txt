cmake_minimum_required(VERSION 3.24)
project(OvergridNative VERSION 3.0.1 LANGUAGES CXX RC)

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
    src/ui/toast_window.cpp
    src/ui/tile_chrome_window.cpp
    src/ui/dock_bar_window.cpp
    src/ui/popups.cpp
    src/ui/overlay_window.cpp
)

target_include_directories(GridOverlay PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk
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
)

# Native C++ Sample Plugins
add_library(overgrid_aspect_clock SHARED
    plugins/aspect_clock/aspect_clock_plugin.cpp
)
target_include_directories(overgrid_aspect_clock PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/sdk)
set_target_properties(overgrid_aspect_clock PROPERTIES
    PREFIX ""
    OUTPUT_NAME "overgrid_aspect_clock"
)

add_library(overgrid_ytmusic_lite SHARED
    plugins/ytmusic_lite/ytmusic_lite_plugin.cpp
)
target_include_directories(overgrid_ytmusic_lite PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/sdk)
target_link_libraries(overgrid_ytmusic_lite PRIVATE shell32 user32)
set_target_properties(overgrid_ytmusic_lite PROPERTIES
    PREFIX ""
    OUTPUT_NAME "overgrid_ytmusic_lite"
)
