find_package(Threads REQUIRED)
add_library(lumora_runtime ${LUMORA_MODULE_TYPE}
    Simulation.cpp
    PhysicsWorld.cpp
    Scripting.cpp
    GameUi.cpp
    UiDocument.cpp
    UiScreens.cpp
    InputActions.cpp
    SaveData.cpp
    AudioWorld.cpp
    AnimationSystem.cpp
    Navigation.cpp
    Localization.cpp
    GameMenu.cpp
    TimelineSystem.cpp
    AnimatorStateMachine.cpp
    PlutoScript.cpp
    VisualScript.cpp
    VehicleDynamics.cpp
    ProceduralIk.cpp
    ActiveRagdoll.cpp
    RvoCrowd.cpp
    SpatialAcoustics.cpp
    net/Socket.cpp
    net/Transport.cpp
    net/NetSession.cpp
    net/ClientPrediction.cpp
    net/LagCompensation.cpp)
# The Pluto API prelude is compiled into the module.
set(pluto_prelude_inc ${CMAKE_CURRENT_BINARY_DIR}/generated/PlutoPrelude.inc)
add_custom_command(OUTPUT ${pluto_prelude_inc}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/PlutoPrelude.pluto -DOUT=${pluto_prelude_inc}
            -P ${CMAKE_SOURCE_DIR}/cmake/LumoraEmbedText.cmake
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/PlutoPrelude.pluto ${CMAKE_SOURCE_DIR}/cmake/LumoraEmbedText.cmake
    VERBATIM)
target_sources(lumora_runtime PRIVATE ${pluto_prelude_inc})
target_include_directories(lumora_runtime PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
lumora_module_setup(lumora_runtime)
add_library(Lumora::runtime ALIAS lumora_runtime)
# The scripting ABI lives in the SDK header that game libraries compile against.
target_include_directories(lumora_runtime PUBLIC ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/sdk/include)
target_link_libraries(lumora_runtime PUBLIC lumora_scene lumora_input PRIVATE Jolt miniaudio lumora_pluto Recast Detour DetourCrowd Threads::Threads lumora_monocypher lumora_compile_options ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(lumora_runtime PRIVATE ws2_32)
elseif(UNIX AND NOT APPLE)
    target_link_options(lumora_runtime PRIVATE -Wl,--exclude-libs,ALL)
endif()
