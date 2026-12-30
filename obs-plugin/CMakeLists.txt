cmake_minimum_required(VERSION 3.22)

project(
    tiktok-live-dock-plugin
    VERSION 4.0.0
    DESCRIPTION "TikTok LIVE Dock native OBS Studio plugin"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(TLD_BUILD_TESTS "Build Qt unit tests for the plugin" ON)

if(NOT WIN32)
    message(FATAL_ERROR "TikTok LIVE Dock v4 currently supports Windows x64 only.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "TikTok LIVE Dock v4 requires a 64-bit build.")
endif()

# ---------------------------------------------------------------------------
# OBS Studio SDK
#
# OBS does not ship headers or import libraries with its Windows installer.
# Provide:
#   OBS_SDK_DIR  a checkout of the OBS source tree matching the installed OBS
#                version (needs libobs/ and frontend/api/ headers)
#   OBS_LIB_DIR  a directory containing obs.lib and obs-frontend-api.lib
#                generated from the installed OBS DLLs, e.g. with
#                scripts/gen-obs-import-libs.ps1
# Both can also be supplied through environment variables of the same name.
# ---------------------------------------------------------------------------
set(OBS_SDK_DIR "" CACHE PATH "OBS Studio source tree that contains libobs/ and frontend/api/")
set(OBS_LIB_DIR "" CACHE PATH "Directory containing obs.lib and obs-frontend-api.lib")

if(NOT OBS_SDK_DIR AND DEFINED ENV{OBS_SDK_DIR})
    set(OBS_SDK_DIR "$ENV{OBS_SDK_DIR}")
endif()
if(NOT OBS_LIB_DIR AND DEFINED ENV{OBS_LIB_DIR})
    set(OBS_LIB_DIR "$ENV{OBS_LIB_DIR}")
endif()
if(NOT OBS_SDK_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/obs-sdk/src/libobs/obs.h")
    set(OBS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/obs-sdk/src")
endif()
if(NOT OBS_LIB_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/obs-sdk/lib/obs.lib")
    set(OBS_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/obs-sdk/lib")
endif()

set(OBS_OBS_LIB "${OBS_LIB_DIR}/obs.lib")
set(OBS_FRONTEND_LIB "${OBS_LIB_DIR}/obs-frontend-api.lib")
if(NOT EXISTS "${OBS_SDK_DIR}/libobs/obs.h")
    message(FATAL_ERROR
        "OBS SDK headers not found. Set -DOBS_SDK_DIR=<OBS source tree> (or the OBS_SDK_DIR environment "
        "variable) to a checkout matching your installed OBS version; it must contain libobs/obs.h and "
        "frontend/api/obs-frontend-api.h.")
endif()
if(NOT EXISTS "${OBS_SDK_DIR}/frontend/api/obs-frontend-api.h")
    message(FATAL_ERROR "OBS_SDK_DIR does not contain frontend/api/obs-frontend-api.h: ${OBS_SDK_DIR}")
endif()
if(NOT EXISTS "${OBS_OBS_LIB}" OR NOT EXISTS "${OBS_FRONTEND_LIB}")
    message(FATAL_ERROR
        "OBS import libraries not found in OBS_LIB_DIR='${OBS_LIB_DIR}'. Run "
        "scripts/gen-obs-import-libs.ps1 to generate obs.lib and obs-frontend-api.lib from the installed OBS.")
endif()

# OBS headers include "obsconfig.h", which OBS normally generates during its
# own build. Generate a minimal equivalent so the plugin builds standalone.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/obsconfig.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/obsconfig.h"
    @ONLY
)

# ---------------------------------------------------------------------------
# Qt 6
# ---------------------------------------------------------------------------
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network)
if(TLD_BUILD_TESTS)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
endif()

# ---------------------------------------------------------------------------
# Core library shared by the OBS module and the unit tests
# ---------------------------------------------------------------------------
add_library(tld-plugin-core STATIC
    src/protocol.cpp
    src/format.cpp
    src/paths.cpp
    src/engine-launcher.cpp
    src/engine-client.cpp
    src/app-state.cpp
    src/sound-player.cpp
    src/theme.cpp
    src/widgets.cpp
    src/docks/statistics-dock.cpp
    src/docks/activity-dock.cpp
    src/docks/alerts-dock.cpp
    src/docks/settings-dock.cpp
    src/docks/session-dock.cpp
    src/version.h
)
target_include_directories(tld-plugin-core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(tld-plugin-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
)
if(WIN32)
    target_link_libraries(tld-plugin-core PUBLIC winmm)
endif()
target_compile_definitions(tld-plugin-core PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
if(MSVC)
    target_compile_options(tld-plugin-core PUBLIC /utf-8 /W3 /permissive- /Zc:__cplusplus)
endif()

# ---------------------------------------------------------------------------
# OBS plugin module (obs-plugins/64bit/tiktok-live-dock.dll)
# ---------------------------------------------------------------------------
add_library(tiktok-live-dock MODULE
    src/plugin-main.cpp
    src/version.h
)
set_target_properties(tiktok-live-dock PROPERTIES
    PREFIX ""
    OUTPUT_NAME "tiktok-live-dock"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out/obs-plugins/64bit"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out/obs-plugins/64bit"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out/lib"
)
target_include_directories(tiktok-live-dock PRIVATE
    "${OBS_SDK_DIR}/libobs"
    "${OBS_SDK_DIR}/frontend/api"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_link_libraries(tiktok-live-dock PRIVATE
    tld-plugin-core
    "${OBS_OBS_LIB}"
    "${OBS_FRONTEND_LIB}"
)
if(MSVC)
    target_compile_options(tiktok-live-dock PRIVATE /utf-8 /W3 /permissive- /Zc:__cplusplus)
    # OBS plugin convention: keep the module self-contained and do not depend
    # on the C++ runtime redistributable being newer than what OBS ships.
    target_link_options(tiktok-live-dock PRIVATE /INCREMENTAL:NO)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(TLD_BUILD_TESTS)
    enable_testing()

    function(tld_add_qt_test name)
        add_executable(${name} ${ARGN})
        target_link_libraries(${name} PRIVATE tld-plugin-core Qt6::Test)
        set_target_properties(${name} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/out/tests"
        )
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            TIMEOUT 120
        )
    endfunction()

    tld_add_qt_test(tst_protocol tests/tst_protocol.cpp)
    tld_add_qt_test(tst_docks tests/tst_docks.cpp)
endif()

install(TARGETS tiktok-live-dock
    RUNTIME DESTINATION obs-plugins/64bit
    LIBRARY DESTINATION obs-plugins/64bit
)
