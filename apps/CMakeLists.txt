add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/build_center_embedded.hpp
    COMMAND ${CMAKE_COMMAND}
        -DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/build-center.html
        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/build_center_embedded.hpp
        -DVAR_NAME=BUILD_CENTER_HTML_DATA
        -P ${CMAKE_SOURCE_DIR}/embed.cmake
    DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/build-center.html
        ${CMAKE_SOURCE_DIR}/embed.cmake
)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/build_center_app_icons.hpp
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
        -File ${CMAKE_SOURCE_DIR}/apps/embed-app-icons.ps1
        -CatalogPath ${CMAKE_SOURCE_DIR}/apps/apps.json
        -OutputPath ${CMAKE_CURRENT_BINARY_DIR}/build_center_app_icons.hpp
    DEPENDS
        ${CMAKE_SOURCE_DIR}/apps/apps.json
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

add_executable(y4hrware-build-center WIN32
    build_center_main.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/build_center_embedded.hpp
    ${CMAKE_CURRENT_BINARY_DIR}/build_center_app_icons.hpp
    ${CMAKE_SOURCE_DIR}/src/app.rc
)
set_target_properties(y4hrware-build-center PROPERTIES OUTPUT_NAME "y4hrware-build-center")
target_include_directories(y4hrware-build-center PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(y4hrware-build-center PRIVATE
    webview::core
    nlohmann_json::nlohmann_json
    dwmapi
    shell32
    user32
)

if(MSVC)
    target_compile_definitions(y4hrware-build-center PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(y4hrware-build-center PRIVATE /guard:cf /sdl /GS
        $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Ob3> $<$<CONFIG:Release>:/Oi> $<$<CONFIG:Release>:/GF>
        $<$<CONFIG:Release>:/Zc:inline> $<$<CONFIG:Release>:/Brepro>)
    target_link_options(y4hrware-build-center PRIVATE /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA
        $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/CETCOMPAT> $<$<CONFIG:Release>:/INCREMENTAL:NO>
        $<$<CONFIG:Release>:/RELEASE> $<$<CONFIG:Release>:/Brepro>)
endif()
