# LuaLum VM: Lumora's vendored, single-TU amalgamated fork of Lua 5.4.8 (MIT).
# Compiles in a fraction of a second (~0.3s) and enables whole-VM inlining.
# Excludes standalone CLI binaries and unused io/package/debug stdlibs.
add_library(lualum STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/lualum_unity.c")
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
    target_compile_options(lualum PRIVATE /W0 /O2 /Ob3 /Oi /Ot /Gy)
else()
    target_compile_options(lualum PRIVATE -w -O3 -fomit-frame-pointer)
endif()
