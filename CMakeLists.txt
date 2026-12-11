cmake_minimum_required(VERSION 3.20)
project(PeakSwap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /utf-8 /permissive- /EHsc /fp:precise)
endif()

add_library(peakswap_dsp STATIC
    src/dsp/BiquadFilter.cpp
    src/dsp/PeakLimiter.cpp
    src/dsp/AudioPipeline.cpp
)

target_include_directories(peakswap_dsp PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shared
    ${CMAKE_CURRENT_SOURCE_DIR}/src/dsp
)

# Phase 3: Native Windows Audio Processing Object (PeakSwap.APO.dll)
add_library(PeakSwap_APO SHARED
    src/apo/SimpleAudioMediaType.cpp
    src/apo/SharedMemoryHost.cpp
    src/apo/PeakSwapAPO.cpp
    src/apo/DllMain.cpp
    src/apo/PeakSwapAPO.def
)

set_target_properties(PeakSwap_APO PROPERTIES
    OUTPUT_NAME "PeakSwap.APO"
    PREFIX ""
)

target_compile_definitions(PeakSwap_APO PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
)

target_link_libraries(PeakSwap_APO PRIVATE
    peakswap_dsp
    ole32
    advapi32
    uuid
)

# Phase 3: Safe Elevated Per-Device Installer (PeakSwap.Installer.exe)
add_executable(PeakSwap_Installer
    src/installer/RegistryBackup.cpp
    src/installer/main.cpp
    src/tray/app.rc
)

set_target_properties(PeakSwap_Installer PROPERTIES
    OUTPUT_NAME "PeakSwap.Installer"
)

target_include_directories(PeakSwap_Installer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shared
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tray
    ${CMAKE_CURRENT_SOURCE_DIR}/assets
)

target_compile_definitions(PeakSwap_Installer PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
)

target_link_libraries(PeakSwap_Installer PRIVATE
    advapi32
    ole32
    uuid
)

# Phase 2 + Phase 3 IPC: System Tray & Settings UI (PeakSwap.exe)
add_executable(PeakSwap WIN32
    src/tray/main.cpp
    src/tray/AudioDeviceManager.cpp
    src/tray/ConfigStore.cpp
    src/tray/SharedMemoryClient.cpp
    src/tray/TrayIconRenderer.cpp
    src/tray/WindowTargetMonitor.cpp
    src/tray/SettingsWindow.cpp
    src/tray/TrayApp.cpp
    src/tray/app.rc
)

target_include_directories(PeakSwap PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/assets
)

target_compile_definitions(PeakSwap PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
)

target_link_libraries(PeakSwap PRIVATE
    peakswap_dsp
    ole32
    uuid
    shell32
    user32
    gdi32
    gdiplus
    comctl32
    dwmapi
    advapi32
    uxtheme
)

enable_testing()

add_executable(peakswap_dsp_tests
    tests/dsp_tests.cpp
)
target_link_libraries(peakswap_dsp_tests PRIVATE peakswap_dsp)
add_test(NAME PeakSwapDspTests COMMAND peakswap_dsp_tests)

add_executable(peakswap_apo_tests
    tests/apo_tests.cpp
    src/tray/SharedMemoryClient.cpp
)
target_include_directories(peakswap_apo_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shared
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tray
)
target_compile_definitions(peakswap_apo_tests PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
)
target_link_libraries(peakswap_apo_tests PRIVATE
    peakswap_dsp
    ole32
    uuid
    advapi32
    shell32
)
add_test(NAME PeakSwapApoTests COMMAND peakswap_apo_tests)
