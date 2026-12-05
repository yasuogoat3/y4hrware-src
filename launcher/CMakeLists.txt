add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/launcher_ui_embedded.hpp
    COMMAND ${CMAKE_COMMAND} -DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/ui.html -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/launcher_ui_embedded.hpp -DVAR_NAME=LAUNCHER_UI_HTML_DATA -P ${CMAKE_SOURCE_DIR}/embed.cmake
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/ui.html ${CMAKE_SOURCE_DIR}/embed.cmake
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/launcher_apps_embedded.hpp
    COMMAND ${CMAKE_COMMAND} -DINPUT_FILE=${CMAKE_SOURCE_DIR}/apps/apps.json -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/launcher_apps_embedded.hpp -DVAR_NAME=LAUNCHER_APPS_DATA -P ${CMAKE_SOURCE_DIR}/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/apps/apps.json ${CMAKE_SOURCE_DIR}/embed.cmake
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/launcher_app_icons.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File ${CMAKE_SOURCE_DIR}/apps/embed-app-icons.ps1
        -CatalogPath ${CMAKE_SOURCE_DIR}/apps/apps.json
        -OutputPath ${CMAKE_CURRENT_BINARY_DIR}/launcher_app_icons.hpp
    DEPENDS ${CMAKE_SOURCE_DIR}/apps/apps.json
        ${CMAKE_SOURCE_DIR}/apps/embed-app-icons.ps1
        ${CMAKE_SOURCE_DIR}/icon.ico
        ${CMAKE_SOURCE_DIR}/icon-clips.ico
        ${CMAKE_SOURCE_DIR}/icon-macro.ico
        ${CMAKE_SOURCE_DIR}/icon-flags.ico
        ${CMAKE_SOURCE_DIR}/icon-strap.ico
        ${CMAKE_SOURCE_DIR}/icon-accounts.ico
        ${CMAKE_SOURCE_DIR}/icon-server.ico
        ${CMAKE_SOURCE_DIR}/icon-music.ico
)

add_executable(y4hrware-launcher WIN32
    main.cpp
    app.rc
    app.manifest
    ${CMAKE_CURRENT_BINARY_DIR}/launcher_ui_embedded.hpp
    ${CMAKE_CURRENT_BINARY_DIR}/launcher_apps_embedded.hpp
    ${CMAKE_CURRENT_BINARY_DIR}/launcher_app_icons.hpp
    ${CMAKE_BINARY_DIR}/launcher_version.hpp
    ${CMAKE_BINARY_DIR}/launcher_version.rc
)

target_link_libraries(y4hrware-launcher PRIVATE webview::core nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(y4hrware-launcher PRIVATE kernel32 psapi winhttp dwmapi urlmon shell32 bcrypt crypt32)
endif()

target_include_directories(y4hrware-launcher PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_BINARY_DIR})
target_compile_definitions(y4hrware-launcher PRIVATE
    "Y4H_LAUNCHER_VERSION=\"${Y4H_LAUNCHER_VERSION}\"")
if(Y4H_TEST_DISABLE_AUTO_UPDATE)
    target_compile_definitions(y4hrware-launcher PRIVATE Y4H_DISABLE_AUTO_UPDATE=1)
endif()
if(Y4H_TEMPORARY_OFFLINE_MODE)
    target_compile_definitions(y4hrware-launcher PRIVATE Y4H_TEMPORARY_OFFLINE_MODE=1)
endif()
if(Y4H_LOCAL_NO_LICENSE_MODE)
    target_compile_definitions(y4hrware-launcher PRIVATE Y4H_LOCAL_NO_LICENSE_MODE=1)
endif()

if(MSVC)
    target_compile_options(y4hrware-launcher PRIVATE /guard:cf /sdl /GS
        $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:Release>:/Oi> $<$<CONFIG:Release>:/GF>
        $<$<CONFIG:Release>:/Zc:inline> $<$<CONFIG:Release>:/Brepro>)
    target_link_options(y4hrware-launcher PRIVATE /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
        /MANIFEST:NO
        $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/CETCOMPAT> $<$<CONFIG:Release>:/INCREMENTAL:NO>
        $<$<CONFIG:Release>:/RELEASE> $<$<CONFIG:Release>:/Brepro>)
endif()
