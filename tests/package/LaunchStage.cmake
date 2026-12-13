cmake_minimum_required(VERSION 3.21)
# Strip developer SDKs, QML/plugin lookup overrides and renderer fallbacks.
set(ENV{PATH} "$ENV{SystemRoot}/System32;$ENV{SystemRoot}")
foreach(name IN ITEMS QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML2_IMPORT_PATH QML_IMPORT_PATH
        QT_QUICK_BACKEND QT_QPA_PLATFORM QSG_RHI_BACKEND QSG_RHI_PREFER_SOFTWARE_RENDERER)
    unset(ENV{${name}})
endforeach()
set(ENV{QML_DISABLE_DISK_CACHE} 1)
set(ENV{QT_QPA_PLATFORM} windows)
if(renderer STREQUAL "d3d11")
    set(ENV{QSG_RHI_BACKEND} d3d11)
elseif(renderer STREQUAL "software")
    set(ENV{QT_QUICK_BACKEND} software)
else()
    message(FATAL_ERROR "Specify d3d11 or software.")
endif()
# CMake starts Windows children with a hidden startup window. A shell launch
# with an explicit normal show state exercises the visible desktop entry point.
execute_process(COMMAND "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe"
    -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File "${CMAKE_CURRENT_LIST_DIR}/ShowPackage.ps1"
    -Executable "${stage}/FrameMate.exe" -Renderer "${renderer}" TIMEOUT 40 RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "FrameMate ${renderer} package check returned ${result}; see PackageCheck.cpp for the failed check.")
endif()
message(STATUS "FrameMate passed ${renderer} using the installed Windows platform, tray, settings, dictionary, VAD and network plugin.")
