# LuaLum VM: Lumora's vendored, streamlined fork of Lua 5.4.8 (MIT).
# Excludes standalone CLI/compiler binaries (lua.c, luac.c, onelua.c) for fast builds across
# Windows, Linux, Android, and WebAssembly/Emscripten.
file(GLOB LUALUM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c")

add_library(lualum STATIC ${LUALUM_SOURCES})
target_include_directories(lualum PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(lualum PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    target_compile_definitions(lualum PRIVATE LUA_USE_LINUX)
elseif(APPLE)
    target_compile_definitions(lualum PRIVATE LUA_USE_MACOSX)
endif()

if(MSVC)
    target_compile_options(lualum PRIVATE /W0)
else()
    target_compile_options(lualum PRIVATE -w)
endif()
