cmake_minimum_required(VERSION 3.16)
project(y4hrware_app LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(Y4H_UI_FILE "${CMAKE_SOURCE_DIR}/ui-redesign.html" CACHE FILEPATH "HTML interface embedded in the Y4hrware executable")
set(Y4H_APP_PROFILE "" CACHE STRING "Application profile for the standalone variant target")
set(Y4H_APP_PROFILE_CONFIG_FILE "" CACHE FILEPATH "Build-generated CMake variables for the selected app profile")
option(Y4H_TEST_DISABLE_AUTO_UPDATE "Disable automatic application updates in test builds" OFF)
option(Y4H_TEMPORARY_OFFLINE_MODE "Build a temporary offline release without license or database services" OFF)
option(Y4H_LOCAL_NO_LICENSE_MODE "Build a local test app without license activation or heartbeat" OFF)
if(Y4H_TEMPORARY_OFFLINE_MODE OR Y4H_LOCAL_NO_LICENSE_MODE)
    set(Y4H_TEST_DISABLE_AUTO_UPDATE ON CACHE BOOL
        "Disable automatic application updates in local test builds" FORCE)
endif()

execute_process(
  COMMAND powershell -NoProfile -ExecutionPolicy Bypass
      -File "${CMAKE_SOURCE_DIR}/apps/generate-profile-headers.ps1"
      -CatalogPath "${CMAKE_SOURCE_DIR}/apps/apps.json"
      -OutputDirectory "${CMAKE_CURRENT_BINARY_DIR}"
  RESULT_VARIABLE Y4H_PROFILE_GENERATION_RESULT
)
if(NOT Y4H_PROFILE_GENERATION_RESULT EQUAL 0)
  message(FATAL_ERROR "Could not generate application profile headers from apps/apps.json.")
endif()
include("${CMAKE_CURRENT_BINARY_DIR}/app_versions.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/apps/apps.json"
    "${CMAKE_SOURCE_DIR}/apps/generate-profile-headers.ps1")

include(FetchContent)
set(WEBVIEW_BUILD_SHARED_LIBRARY OFF CACHE BOOL "Do not ship a webview DLL" FORCE)
set(WEBVIEW_BUILD_STATIC_LIBRARY OFF CACHE BOOL "Use the header-only webview implementation" FORCE)
FetchContent_Declare(
  webview
  GIT_REPOSITORY https://github.com/webview/webview
  GIT_TAG 0.12.0
)
FetchContent_MakeAvailable(webview)

if(WIN32)
  set(_y4h_webview_header "${webview_SOURCE_DIR}/core/include/webview/webview.h")
  file(READ "${_y4h_webview_header}" _y4h_webview_header_contents)
  # Keep the large resize transition; the controller callback makes its initial surface transparent.
  set(_y4h_default_webview_size [=[      constexpr const int initial_width = 640;
      constexpr const int initial_height = 480;]=])
  set(_y4h_app_webview_size [=[      constexpr const int initial_width = 1180;
      constexpr const int initial_height = 760;]=])
  set(_y4h_previous_webview_size [=[      constexpr const int initial_width = 1179;
      constexpr const int initial_height = 759;]=])
  string(FIND "${_y4h_webview_header_contents}" "${_y4h_app_webview_size}" _y4h_app_size_offset)
  string(FIND "${_y4h_webview_header_contents}" "${_y4h_previous_webview_size}" _y4h_previous_size_offset)
  if(NOT _y4h_app_size_offset EQUAL -1 OR NOT _y4h_previous_size_offset EQUAL -1)
    if(NOT _y4h_app_size_offset EQUAL -1)
      set(_y4h_old_webview_size "${_y4h_app_webview_size}")
    else()
      set(_y4h_old_webview_size "${_y4h_previous_webview_size}")
    endif()
    string(REPLACE "${_y4h_old_webview_size}" "${_y4h_default_webview_size}"
      _y4h_webview_header_contents "${_y4h_webview_header_contents}")
    file(WRITE "${_y4h_webview_header}" "${_y4h_webview_header_contents}")
  else()
    string(FIND "${_y4h_webview_header_contents}" "${_y4h_default_webview_size}" _y4h_default_size_offset)
    if(_y4h_default_size_offset EQUAL -1)
      message(FATAL_ERROR "The pinned webview source has an unexpected initial window size.")
    endif()
  endif()

  set(_y4h_webview_controller_callback [=[
          controller->AddRef();
          webview->AddRef();
          m_controller = controller;
          m_webview = webview;
]=])
  set(_y4h_webview_patched_controller_callback [=[
          controller->AddRef();
          webview->AddRef();
          ICoreWebView2Controller2 *controller2 = nullptr;
          if (SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) &&
              controller2) {
            const COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
            controller2->put_DefaultBackgroundColor(transparent);
            controller2->Release();
          }
          m_controller = controller;
          m_webview = webview;
]=])
  string(FIND "${_y4h_webview_header_contents}" "${_y4h_webview_controller_callback}"
    _y4h_controller_callback_offset)
  if(NOT _y4h_controller_callback_offset EQUAL -1)
    string(REPLACE "${_y4h_webview_controller_callback}" "${_y4h_webview_patched_controller_callback}"
      _y4h_webview_header_contents "${_y4h_webview_header_contents}")
    file(WRITE "${_y4h_webview_header}" "${_y4h_webview_header_contents}")
  else()
    string(FIND "${_y4h_webview_header_contents}" "${_y4h_webview_patched_controller_callback}"
      _y4h_patched_controller_callback_offset)
    if(_y4h_patched_controller_callback_offset EQUAL -1)
      message(FATAL_ERROR "The pinned webview controller callback has an unexpected implementation.")
    endif()
  endif()

  set(_y4h_webview_window_create [=[
      CreateWindowW(L"webview", L"", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                    CW_USEDEFAULT, 0, 0, nullptr, nullptr, hInstance, this);
]=])
  set(_y4h_webview_frameless_window_create [=[
      CreateWindowW(L"webview", L"", WS_OVERLAPPEDWINDOW & ~WS_CAPTION,
                    CW_USEDEFAULT, CW_USEDEFAULT, 0, 0, nullptr, nullptr, hInstance, this);
]=])
  string(FIND "${_y4h_webview_header_contents}" "${_y4h_webview_window_create}"
    _y4h_window_create_offset)
  if(NOT _y4h_window_create_offset EQUAL -1)
    string(REPLACE "${_y4h_webview_window_create}" "${_y4h_webview_frameless_window_create}"
      _y4h_webview_header_contents "${_y4h_webview_header_contents}")
    file(WRITE "${_y4h_webview_header}" "${_y4h_webview_header_contents}")
  else()
    string(FIND "${_y4h_webview_header_contents}" "${_y4h_webview_frameless_window_create}"
      _y4h_frameless_window_create_offset)
    if(_y4h_frameless_window_create_offset EQUAL -1)
      message(FATAL_ERROR "The pinned webview window creation has an unexpected implementation.")
    endif()
  endif()

  set(_y4h_webview_initial_show [=[
    if (m_owns_window) {
      ShowWindow(m_window, SW_SHOW);
      UpdateWindow(m_window);
      SetFocus(m_window);
    }
]=])
  set(_y4h_webview_deferred_show [=[
    // The host configures the native frame before displaying the window.
]=])
  string(FIND "${_y4h_webview_header_contents}" "${_y4h_webview_initial_show}"
    _y4h_initial_show_offset)
  if(NOT _y4h_initial_show_offset EQUAL -1)
    string(REPLACE "${_y4h_webview_initial_show}" "${_y4h_webview_deferred_show}"
      _y4h_webview_header_contents "${_y4h_webview_header_contents}")
    file(WRITE "${_y4h_webview_header}" "${_y4h_webview_header_contents}")
  else()
    string(FIND "${_y4h_webview_header_contents}" "${_y4h_webview_deferred_show}"
      _y4h_deferred_show_offset)
    if(_y4h_deferred_show_offset EQUAL -1)
      message(FATAL_ERROR "The pinned webview window initialization has an unexpected implementation.")
    endif()
  endif()
endif()

set(Y4H_MAIN_APP_SOURCES
    src/main.cpp
    src/license_heartbeat.cpp
    src/macro_document.cpp
    src/settings_store.cpp
    src/injector.cpp
    src/roblox_bootstrapper.cpp
    src/roblox_cache_cleaner.cpp
    src/discord_rpc.cpp
    src/roblox_rpc.cpp
    src/roblox_deployment.cpp
    src/roblox_matchmaking.cpp
    src/clip_recorder.cpp
    src/clip_audio_capture.cpp
    src/clip_recovery.cpp
    src/roblox_appearance.cpp
    src/music_controller.cpp
)
add_executable(y4hrware WIN32 ${Y4H_MAIN_APP_SOURCES} src/app.rc)
target_compile_definitions(y4hrware PRIVATE Y4H_APP_PROFILE_FULL=1
    "Y4H_APP_VERSION=\"${Y4H_APP_VERSION_FULL}\"")
target_sources(y4hrware PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/app_profile_full.hpp"
    "${CMAKE_CURRENT_BINARY_DIR}/app_profile_full_version.rc")

# Dedicated Clip Manager. It shares the native recorder/storage engine with
# Y4hrware but launches into a clip-only desktop shell.
add_executable(y4hrware_clips WIN32
    src/clip_manager_main.cpp
    src/clip_updater.cpp
    src/clip_recovery.cpp
    src/settings_store.cpp
    src/clip_recorder.cpp
    src/clip_audio_capture.cpp
    src/app_clips.rc
)
target_compile_definitions(y4hrware_clips PRIVATE Y4H_APP_PROFILE_CLIP=1)
target_compile_definitions(y4hrware_clips PRIVATE
    "Y4H_APP_VERSION=\"${Y4H_APP_VERSION_CLIP}\"")
target_sources(y4hrware_clips PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/app_profile_clip.hpp"
    "${CMAKE_CURRENT_BINARY_DIR}/app_profile_clip_version.rc")
set_target_properties(y4hrware PROPERTIES OUTPUT_NAME "Y4hrware")
set_target_properties(y4hrware_clips PROPERTIES OUTPUT_NAME "y4hrware-clip")

find_package(nlohmann_json CONFIG REQUIRED)
target_link_libraries(y4hrware PRIVATE webview::core nlohmann_json::nlohmann_json)
target_link_libraries(y4hrware_clips PRIVATE webview::core nlohmann_json::nlohmann_json)

add_executable(y4hrware_asset_proxy WIN32
    src/asset_proxy_worker_main.cpp
    src/asset_proxy_worker.cpp
    src/asset_proxy_server.cpp
    src/asset_config.cpp
)
if(Y4H_TEST_DISABLE_AUTO_UPDATE)
    target_compile_definitions(y4hrware_asset_proxy PRIVATE Y4H_DISABLE_AUTO_UPDATE=1)
endif()
if(Y4H_TEMPORARY_OFFLINE_MODE)
    target_compile_definitions(y4hrware_asset_proxy PRIVATE Y4H_TEMPORARY_OFFLINE_MODE=1)
endif()
set_target_properties(y4hrware_asset_proxy PROPERTIES OUTPUT_NAME "y4hrware-asset-proxy")
target_link_libraries(y4hrware_asset_proxy PRIVATE webview::core nlohmann_json::nlohmann_json)
add_dependencies(y4hrware y4hrware_asset_proxy)

# Win32 APIs used by injector.cpp:
#   kernel32  — OpenProcess, WriteProcessMemory, ReadProcessMemory, TerminateProcess
#   psapi     — GetProcessImageFileName (alternative process lookup, future-proof)
if(WIN32)
    find_package(OpenSSL REQUIRED COMPONENTS SSL Crypto)
    target_link_libraries(y4hrware PRIVATE kernel32 psapi winhttp version dwmapi gdiplus gdi32 user32 shell32 ole32 crypt32 bcrypt advapi32 iphlpapi ws2_32 mfplat mfreadwrite mfuuid d3d10 d3d11 dxgi uuid windowsapp windowscodecs)
    target_link_libraries(y4hrware_clips PRIVATE kernel32 psapi winhttp version dwmapi gdiplus gdi32 user32 shell32 ole32 crypt32 bcrypt mfplat mfreadwrite mfuuid d3d10 d3d11 dxgi uuid windowsapp windowscodecs)
    target_link_libraries(y4hrware_asset_proxy PRIVATE OpenSSL::SSL OpenSSL::Crypto
        kernel32 user32 shell32 ole32 crypt32 bcrypt ws2_32 winhttp)
endif()

# Generate C++ headers containing the UI
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ui_embedded.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/embed.ps1
        -InputFile ${Y4H_UI_FILE}
        -ScriptFile ${CMAKE_SOURCE_DIR}/ui_clips.js
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/ui_embedded.hpp
        -VarName UI_HTML_DATA
    DEPENDS ${Y4H_UI_FILE} ${CMAKE_SOURCE_DIR}/ui_clips.js ${CMAKE_SOURCE_DIR}/icon.png ${CMAKE_SOURCE_DIR}/embed.ps1
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/clip_manager_embedded.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/embed.ps1
        -InputFile ${CMAKE_SOURCE_DIR}/clip-manager.html
        -ScriptFile ${CMAKE_SOURCE_DIR}/clip-manager.js
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/clip_manager_embedded.hpp
        -VarName CLIP_MANAGER_HTML_DATA
    DEPENDS ${CMAKE_SOURCE_DIR}/clip-manager.html ${CMAKE_SOURCE_DIR}/clip-manager.js ${CMAKE_SOURCE_DIR}/embed.ps1
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/amcache_parser_embedded.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/embed.ps1
        -InputFile ${CMAKE_SOURCE_DIR}/tools/amcacheparser/AmcacheParser.zip
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/amcache_parser_embedded.hpp
        -VarName AMCACHE_PARSER_ZIP_DATA
        -Binary
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/amcacheparser/AmcacheParser.zip ${CMAKE_SOURCE_DIR}/embed.ps1
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/macro_overlay_embedded.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/embed.ps1
        -InputFile ${CMAKE_SOURCE_DIR}/macro_overlay.html
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/macro_overlay_embedded.hpp
        -VarName MACRO_OVERLAY_HTML_DATA
    DEPENDS ${CMAKE_SOURCE_DIR}/macro_overlay.html ${CMAKE_SOURCE_DIR}/embed.ps1
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/music_overlay_embedded.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/embed.ps1
        -InputFile ${CMAKE_SOURCE_DIR}/music_overlay.html
        -FontFile ${CMAKE_SOURCE_DIR}/assets/fonts/KGPerfectPenmanship.ttf
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/music_overlay_embedded.hpp
        -VarName MUSIC_OVERLAY_HTML_DATA
    DEPENDS ${CMAKE_SOURCE_DIR}/music_overlay.html
        ${CMAKE_SOURCE_DIR}/assets/fonts/KGPerfectPenmanship.ttf
        ${CMAKE_SOURCE_DIR}/embed.ps1
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/changelog_embedded.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/prepare_app_changelog.ps1
        -InputFile ${CMAKE_SOURCE_DIR}/CHANGELOG.md
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/CHANGELOG_APP.md
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/embed.ps1
        -InputFile ${CMAKE_CURRENT_BINARY_DIR}/CHANGELOG_APP.md
        -OutputFile ${CMAKE_CURRENT_BINARY_DIR}/changelog_embedded.hpp
        -VarName CHANGELOG_MARKDOWN_DATA
    DEPENDS ${CMAKE_SOURCE_DIR}/CHANGELOG.md ${CMAKE_SOURCE_DIR}/prepare_app_changelog.ps1 ${CMAKE_SOURCE_DIR}/embed.ps1
)

target_include_directories(y4hrware PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_sources(y4hrware PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/ui_embedded.hpp)
target_sources(y4hrware PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/amcache_parser_embedded.hpp)
target_sources(y4hrware PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/macro_overlay_embedded.hpp)
target_sources(y4hrware PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/music_overlay_embedded.hpp)
target_sources(y4hrware PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/changelog_embedded.hpp)

target_include_directories(y4hrware_clips PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_sources(y4hrware_clips PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}/clip_manager_embedded.hpp)

if(Y4H_APP_PROFILE)
    set(Y4H_STANDALONE_PROFILES macro flags strap accounts server music)
    if(NOT Y4H_APP_PROFILE IN_LIST Y4H_STANDALONE_PROFILES)
        message(FATAL_ERROR "Unsupported standalone application profile: ${Y4H_APP_PROFILE}")
    endif()
    if(NOT Y4H_APP_PROFILE_CONFIG_FILE OR NOT EXISTS "${Y4H_APP_PROFILE_CONFIG_FILE}")
        message(FATAL_ERROR "Build the profile with apps/build.ps1 so its generated profile config is available.")
    endif()
    include("${Y4H_APP_PROFILE_CONFIG_FILE}")

    file(TO_CMAKE_PATH "${Y4H_PROFILE_ICON_PATH}" Y4H_APP_PROFILE_ICON_PATH)
    configure_file(
        "${CMAKE_SOURCE_DIR}/src/app_profile_resource.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/app_profile_resource.rc"
        @ONLY
    )
    configure_file(
        "${CMAKE_CURRENT_BINARY_DIR}/app_profile_${Y4H_APP_PROFILE}.hpp"
        "${CMAKE_CURRENT_BINARY_DIR}/app_profile_selected.hpp"
        COPYONLY
    )
    string(TOUPPER "${Y4H_APP_PROFILE}" Y4H_PROFILE_COMPILE_ID)
    set(Y4H_PROFILE_VERSION_VARIABLE "Y4H_APP_VERSION_${Y4H_PROFILE_COMPILE_ID}")
    add_executable(y4hrware_profile WIN32
        ${Y4H_MAIN_APP_SOURCES}
        "${CMAKE_CURRENT_BINARY_DIR}/app_profile_selected.hpp"
        "${CMAKE_CURRENT_BINARY_DIR}/app_profile_resource.rc"
    )
    set_target_properties(y4hrware_profile PROPERTIES OUTPUT_NAME "${Y4H_PROFILE_EXE_NAME}")
    target_include_directories(y4hrware_profile PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_sources(y4hrware_profile PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/app_profile_${Y4H_APP_PROFILE}_version.rc"
        ${CMAKE_CURRENT_BINARY_DIR}/ui_embedded.hpp
        ${CMAKE_CURRENT_BINARY_DIR}/amcache_parser_embedded.hpp
        ${CMAKE_CURRENT_BINARY_DIR}/macro_overlay_embedded.hpp
        ${CMAKE_CURRENT_BINARY_DIR}/music_overlay_embedded.hpp
        ${CMAKE_CURRENT_BINARY_DIR}/changelog_embedded.hpp
    )
    target_compile_definitions(y4hrware_profile PRIVATE
        Y4H_APP_PROFILE_STANDALONE=1
        "Y4H_APP_VERSION=\"${${Y4H_PROFILE_VERSION_VARIABLE}}\""
        "Y4H_APP_PROFILE_${Y4H_PROFILE_COMPILE_ID}=1"
        "Y4H_APP_PROFILE_NAMESPACE=y4h_app_profile_${Y4H_APP_PROFILE}"
    )
    target_link_libraries(y4hrware_profile PRIVATE webview::core nlohmann_json::nlohmann_json)
    if(WIN32)
        target_link_libraries(y4hrware_profile PRIVATE kernel32 psapi winhttp version dwmapi gdiplus
            gdi32 user32 shell32 ole32 crypt32 bcrypt advapi32 iphlpapi ws2_32 mfplat
            mfreadwrite mfuuid d3d10 d3d11 dxgi uuid windowsapp windowscodecs)
    endif()
    if(Y4H_TEST_DISABLE_AUTO_UPDATE)
        target_compile_definitions(y4hrware_profile PRIVATE Y4H_DISABLE_AUTO_UPDATE=1)
    endif()
    if(Y4H_TEMPORARY_OFFLINE_MODE)
        target_compile_definitions(y4hrware_profile PRIVATE Y4H_TEMPORARY_OFFLINE_MODE=1)
    endif()
    if(Y4H_LOCAL_NO_LICENSE_MODE)
        target_compile_definitions(y4hrware_profile PRIVATE Y4H_LOCAL_NO_LICENSE_MODE=1)
    endif()
    if(MSVC)
        target_compile_definitions(y4hrware_profile PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(y4hrware_profile PRIVATE /guard:cf /sdl /GS
            $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Gy>
            $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:Release>:/Oi> $<$<CONFIG:Release>:/GF>
            $<$<CONFIG:Release>:/Zc:inline> $<$<CONFIG:Release>:/Brepro>)
        target_link_options(y4hrware_profile PRIVATE /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
            $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
            $<$<CONFIG:Release>:/CETCOMPAT> $<$<CONFIG:Release>:/INCREMENTAL:NO>
            $<$<CONFIG:Release>:/RELEASE> $<$<CONFIG:Release>:/Brepro>)
    endif()
endif()

if(Y4H_TEST_DISABLE_AUTO_UPDATE)
    target_compile_definitions(y4hrware PRIVATE Y4H_DISABLE_AUTO_UPDATE=1)
    target_compile_definitions(y4hrware_clips PRIVATE Y4H_DISABLE_AUTO_UPDATE=1)
endif()

if(Y4H_TEMPORARY_OFFLINE_MODE)
    target_compile_definitions(y4hrware PRIVATE Y4H_TEMPORARY_OFFLINE_MODE=1)
    target_compile_definitions(y4hrware_clips PRIVATE Y4H_TEMPORARY_OFFLINE_MODE=1)
endif()
if(Y4H_LOCAL_NO_LICENSE_MODE)
    target_compile_definitions(y4hrware PRIVATE Y4H_LOCAL_NO_LICENSE_MODE=1)
    target_compile_definitions(y4hrware_clips PRIVATE Y4H_LOCAL_NO_LICENSE_MODE=1)
endif()

if(MSVC)
    target_compile_definitions(y4hrware PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(y4hrware PRIVATE /guard:cf /sdl /GS
        $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:Release>:/Oi> $<$<CONFIG:Release>:/GF>
        $<$<CONFIG:Release>:/Zc:inline> $<$<CONFIG:Release>:/Brepro>)
    target_link_options(y4hrware PRIVATE /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
        $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/CETCOMPAT> $<$<CONFIG:Release>:/INCREMENTAL:NO>
        $<$<CONFIG:Release>:/RELEASE> $<$<CONFIG:Release>:/Brepro>)
    target_compile_definitions(y4hrware_clips PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(y4hrware_clips PRIVATE /guard:cf /sdl /GS
        $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:Release>:/Oi> $<$<CONFIG:Release>:/GF>
        $<$<CONFIG:Release>:/Zc:inline> $<$<CONFIG:Release>:/Brepro>)
    target_link_options(y4hrware_clips PRIVATE /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
        $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/CETCOMPAT> $<$<CONFIG:Release>:/INCREMENTAL:NO>
        $<$<CONFIG:Release>:/RELEASE> $<$<CONFIG:Release>:/Brepro>)
    target_compile_definitions(y4hrware_asset_proxy PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(y4hrware_asset_proxy PRIVATE /guard:cf /sdl /GS
        $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:Release>:/Oi> $<$<CONFIG:Release>:/GF>
        $<$<CONFIG:Release>:/Zc:inline> $<$<CONFIG:Release>:/Brepro>)
    target_link_options(y4hrware_asset_proxy PRIVATE /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
        $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/CETCOMPAT> $<$<CONFIG:Release>:/INCREMENTAL:NO>
        $<$<CONFIG:Release>:/RELEASE> $<$<CONFIG:Release>:/Brepro>)
endif()

add_subdirectory(launcher)
add_subdirectory(macro)
add_subdirectory(apps)

