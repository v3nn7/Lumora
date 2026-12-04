# Qt-free standalone player (SDL3 on desktop, HTML5/WebGPU on Emscripten, or headless).
add_library(lumora_standalone_player STATIC
    StandalonePlayer.cpp)
target_include_directories(lumora_standalone_player PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lumora_standalone_player PUBLIC
    lumora_project
    lumora_runtime
    lumora_scene
    lumora_input
    PRIVATE lumora_compile_options)

if(EMSCRIPTEN)
    target_compile_definitions(lumora_standalone_player PUBLIC LUMORA_WEB_PLAYER=1)
elseif(LUMORA_BUILD_STANDALONE_PLAYER)
    find_package(SDL3 QUIET)
    if(SDL3_FOUND)
        target_link_libraries(lumora_standalone_player PRIVATE SDL3::SDL3)
        target_compile_definitions(lumora_standalone_player PRIVATE LUMORA_HAS_SDL3=1)
    endif()
endif()

if(LUMORA_BUILD_STANDALONE_PLAYER OR EMSCRIPTEN)
    add_executable(lumora-player main.cpp)
    target_link_libraries(lumora-player PRIVATE lumora_standalone_player lumora_compile_options)
    if(EMSCRIPTEN)
        set_target_properties(lumora-player PROPERTIES SUFFIX ".html")
    endif()
endif()
