# Application layer: one executable (Lumora) hosting Hub, Editor, Player and headless mode.
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Command-line parsing has no Qt dependency so it can be unit tested.
add_library(lumora_cli ${LUMORA_MODULE_TYPE} main/CommandLine.cpp)
lumora_module_setup(lumora_cli)
target_include_directories(lumora_cli PUBLIC ${CMAKE_SOURCE_DIR}/application)
target_link_libraries(lumora_cli PUBLIC lumora_core PRIVATE lumora_compile_options)
if(NOT LUMORA_BUILD_APP)
    return()
endif()

function(lumora_qt_module name)
    cmake_parse_arguments(M "" "" "SOURCES;DEPS" ${ARGN})
    add_library(lumora_${name} ${LUMORA_MODULE_TYPE} ${M_SOURCES})
    lumora_module_setup(lumora_${name})
    target_include_directories(lumora_${name} PUBLIC ${CMAKE_SOURCE_DIR}/application)
    target_link_libraries(lumora_${name} PUBLIC ${M_DEPS} PRIVATE lumora_compile_options)
endfunction()

lumora_qt_module(appcommon
    SOURCES
        common/AppContext.cpp
        common/QtLogSink.cpp
        common/Theme.cpp
        common/VulkanViewport.cpp
        common/Gamepad.cpp
        common/ProjectUi.cpp
        common/Snapshot.cpp
        common/Preferences.cpp
        common/WaylandPointerLock.cpp
        common/GameExporter.cpp
        common/DiscordPresence.cpp
        common/resources.qrc
    DEPS lumora_project lumora_renderer lumora_runtime lumora_cli Qt6::Widgets Qt6::Svg Qt6::Network)
# Discord Rich Presence reports as this Discord application (Developer Portal > Application ID; it
# is public, not a secret). Empty: the feature is off unless LUMORA_DISCORD_APPLICATION_ID is set
# in the environment.
set(LUMORA_DISCORD_APPLICATION_ID "" CACHE STRING "Discord application id for Rich Presence (empty = off)")
target_compile_definitions(lumora_appcommon PRIVATE LUMORA_DISCORD_APPLICATION_ID="${LUMORA_DISCORD_APPLICATION_ID}")
if(LUMORA_WAYLAND_POINTER_LOCK)
    target_link_libraries(lumora_appcommon PRIVATE lumora_wayland_protocols)
    target_compile_definitions(lumora_appcommon PRIVATE LUMORA_HAS_WAYLAND_POINTER_LOCK=1)
endif()

# micro-ecc: ECDSA P-256 for the session host's self-signed TLS certificate (BSD-2-Clause).
include(FetchContent)
FetchContent_Declare(micro_ecc
    URL https://github.com/kmackay/micro-ecc/archive/refs/tags/v1.1.tar.gz
    URL_HASH SHA256=0e39fba553f6ae1870c3033201d3eaa61a59bf4aa3bdbabed7a26e1bb5b7e890
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(micro_ecc)  # no CMake project: sources only
enable_language(C)
add_library(lumora_uecc STATIC ${micro_ecc_SOURCE_DIR}/uECC.c)
target_include_directories(lumora_uecc SYSTEM PUBLIC ${micro_ecc_SOURCE_DIR})
target_compile_definitions(lumora_uecc PUBLIC uECC_SUPPORTS_secp160r1=0 uECC_SUPPORTS_secp192r1=0
    uECC_SUPPORTS_secp224r1=0 uECC_SUPPORTS_secp256k1=0)

# Live collaboration: session server, client, scene sync, and the host/join dialogs and panel.
lumora_qt_module(collab
    SOURCES
        collab/Protocol.cpp
        collab/AssetTransfer.cpp
        collab/CollabServer.cpp
        collab/CollabClient.cpp
        collab/SceneSync.cpp
        collab/CollabSession.cpp
        collab/CollabUi.cpp
        collab/HostIdentity.cpp
    DEPS lumora_scene lumora_core Qt6::Network Qt6::Widgets)
target_link_libraries(lumora_collab PRIVATE lumora_uecc lumora_monocypher)
if(WIN32)
    # Windows CNG: RSA host keys, which Qt's Schannel backend needs (HostIdentity.cpp).
    target_link_libraries(lumora_collab PRIVATE bcrypt)
endif()

add_subdirectory(launcher)

lumora_qt_module(hub
    SOURCES
        hub/HubWindow.cpp
        hub/EditorsPage.cpp
        hub/HeroBanner.cpp
        hub/HubSettingsPage.cpp
        hub/ProjectDetailsPanel.cpp
        hub/NewProjectDialog.cpp
        hub/ProjectListModel.cpp
        hub/ProjectCardDelegate.cpp
    DEPS lumora_appcommon lumora_launcher)

lumora_qt_module(editor
    SOURCES
        editor/EditorContext.cpp
        editor/Commands.cpp
        editor/EditorWindow.cpp
        editor/EditorViewportClient.cpp
        editor/TransformGizmo.cpp
        editor/ColliderGizmo.cpp
        editor/SceneIcons.cpp
        editor/EntityFactory.cpp
        editor/SceneHierarchyPanel.cpp
        editor/PropertyWidgets.cpp
        editor/InspectorPanel.cpp
        editor/ContentBrowserPanel.cpp
        editor/CodeEditorPanel.cpp
        editor/PlutoAnalyzer.cpp
        editor/ScriptApiCatalog.cpp
        editor/MaterialEditor.cpp
        editor/QuickOpen.cpp
        editor/AddComponentMenu.cpp
        editor/TimelinePanel.cpp
        editor/GraphEditorPanel.cpp
        editor/UiEditorPanel.cpp
        editor/LandscapeEditorPanel.cpp
        editor/TilemapPalettePanel.cpp
        editor/Thumbnails.cpp
        editor/ConsolePanel.cpp
        editor/ProfilerPanel.cpp
        editor/McpServer.cpp
    DEPS lumora_appcommon lumora_collab)
target_link_libraries(lumora_editor PRIVATE lumora_pluto)
if(UNIX AND NOT APPLE)
    target_link_options(lumora_editor PRIVATE -Wl,--exclude-libs,ALL)
endif()

lumora_qt_module(player
    SOURCES player/PlayerWindow.cpp
    DEPS lumora_appcommon)

# Top-level window orchestration and headless mode (linked by the executable and the UI tests).
lumora_qt_module(shell
    SOURCES
        main/Application.cpp
        main/Headless.cpp
        main/Launch.cpp
    DEPS lumora_hub lumora_editor lumora_player)

# Lumora: development build (Hub + editor in one process; on Android this is the unified APK).
# lumora-editor: one installable editor version. lumora-hub: the Hub, which installs editors.
if(ANDROID)
    set(LUMORA_APP_TARGETS Lumora)
else()
    set(LUMORA_APP_TARGETS Lumora lumora-editor lumora-hub)
endif()
foreach(app IN LISTS LUMORA_APP_TARGETS)
    if(app STREQUAL "Lumora")
        set(entry main/main.cpp)
    elseif(app STREQUAL "lumora-editor")
        set(entry main/EditorMain.cpp)
    else()
        set(entry main/HubMain.cpp)
    endif()
    qt_add_executable(${app} ${entry})  # Qt records the plugins its deployment must copy
    target_include_directories(${app} PRIVATE ${CMAKE_SOURCE_DIR}/application)
    target_link_libraries(${app} PRIVATE lumora_shell lumora_compile_options)
    add_dependencies(${app} lumora_shaders)
    if(NOT LUMORA_SHARED_MODULES)
        target_sources(${app} PRIVATE common/resources.qrc)  # a static library would drop them
    endif()
    if(WIN32)
        target_sources(${app} PRIVATE ${CMAKE_SOURCE_DIR}/packaging/windows/lumora.rc)
    elseif(ANDROID)
        set(_android_pkg_dir "${CMAKE_BINARY_DIR}/android-pkg")
        add_custom_target(lumora_android_assets ALL
            DEPENDS lumora_shaders
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_android_pkg_dir}/assets/shaders"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/packaging/android" "${_android_pkg_dir}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${LUMORA_SHADER_OUTPUT_DIR}" "${_android_pkg_dir}/assets/shaders")
        add_dependencies(${app} lumora_android_assets)
        set_target_properties(${app} PROPERTIES
            QT_ANDROID_PACKAGE_SOURCE_DIR "${_android_pkg_dir}"
            QT_ANDROID_MIN_SDK_VERSION 28
            QT_ANDROID_TARGET_SDK_VERSION 34
            QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
            QT_ANDROID_VERSION_CODE 1)
    endif()
    set_target_properties(${app} PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release> INSTALL_RPATH "$ORIGIN/../lib")
endforeach()

# ---- Packages: cmake --install <build> --component editor|hub --prefix <dir> -------------------
#   bin/lumora-editor (or lumora-hub), bin/shaders/*.spv, lib/liblumora_<module>.so + Qt libraries
#   and plugins on Linux; everything in bin/ on Windows (DLLs next to the executable).
get_property(lumora_modules GLOBAL PROPERTY LUMORA_MODULE_TARGETS)
foreach(component editor hub)
    if(LUMORA_SHARED_MODULES)
        install(TARGETS ${lumora_modules}
            RUNTIME DESTINATION bin COMPONENT ${component}
            LIBRARY DESTINATION lib COMPONENT ${component})
    endif()
    install(DIRECTORY ${LUMORA_SHADER_OUTPUT_DIR}/ DESTINATION bin/shaders COMPONENT ${component}
        FILES_MATCHING PATTERN "*.spv")
endforeach()
if(NOT ANDROID)
install(TARGETS lumora-editor RUNTIME DESTINATION bin COMPONENT editor)
foreach(component editor hub)
    install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/THIRD_PARTY.md
                  ${CMAKE_SOURCE_DIR}/engine/renderer/fonts/LICENSE-DejaVu.txt DESTINATION . COMPONENT ${component})
endforeach()
install(TARGETS lumora-hub RUNTIME DESTINATION bin COMPONENT hub)
# Qt's libraries and plugins (platform integrations, image formats, TLS for downloads, ...) go
# into the package. On Linux a deterministic script bundles only Qt and its ICU, never system
# libraries (libstdc++, xcb, Wayland, the Vulkan loader). Windows uses windeployqt through Qt's
# deployment API; the executables link the Qt modules so it knows which plugins they need.
foreach(app lumora-editor lumora-hub)
    string(REPLACE "lumora-" "" component ${app})
    target_link_libraries(${app} PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg)
    if(WIN32 AND LUMORA_SHARED_MODULES)
        # windeployqt decides what to deploy from the Qt imports of the first binary it is given.
        # The thin launchers import only lumora_shell.dll (MSVC drops unused DLL imports), so it
        # inspects the module DLLs instead: the shell first, then every other module.
        set(deploy_libraries "")
        foreach(module IN LISTS lumora_modules)
            if(NOT module STREQUAL "lumora_shell")
                string(APPEND deploy_libraries " \"$<TARGET_FILE:${module}>\"")
            endif()
        endforeach()
        qt_generate_deploy_script(TARGET ${app} OUTPUT_SCRIPT deploy_script CONTENT "
qt_deploy_runtime_dependencies(
    EXECUTABLE \"$<TARGET_FILE:lumora_shell>\"
    ADDITIONAL_LIBRARIES${deploy_libraries}
    GENERATE_QT_CONF
    NO_TRANSLATIONS)
")
        install(SCRIPT ${deploy_script} COMPONENT ${component})
    elseif(WIN32)
        qt_generate_deploy_app_script(TARGET ${app} OUTPUT_SCRIPT deploy_script NO_TRANSLATIONS)
        install(SCRIPT ${deploy_script} COMPONENT ${component})
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(LUMORA_APP ${app})
        set(LUMORA_QT_PLUGIN_DIR "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
        set(LUMORA_QT_LIB_DIR "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
        configure_file(${CMAKE_SOURCE_DIR}/cmake/LumoraDeployLinux.cmake.in
                       ${CMAKE_BINARY_DIR}/deploy/${app}.cmake @ONLY)
        install(SCRIPT ${CMAKE_BINARY_DIR}/deploy/${app}.cmake COMPONENT ${component})
    endif()
endforeach()
endif()
