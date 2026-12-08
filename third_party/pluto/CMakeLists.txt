# Pluto (MIT): actively maintained Lua 5.4 fork with optional types, classes, compound
# assignment, switch, try/catch, and Soup standard library.

file(GLOB PLUTO_SOUP_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vendor/Soup/soup/*.cpp")

add_library(lumora_pluto_soup STATIC ${PLUTO_SOUP_SOURCES})
target_include_directories(lumora_pluto_soup SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vendor/Soup")
set_target_properties(lumora_pluto_soup PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_STANDARD 20
    CXX_VISIBILITY_PRESET hidden)
if(MSVC)
    target_compile_definitions(lumora_pluto_soup PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(lumora_pluto_soup PRIVATE /W0 /O2)
else()
    target_compile_options(lumora_pluto_soup PRIVATE -w -O3)
endif()
if(WIN32)
    target_link_libraries(lumora_pluto_soup PUBLIC ws2_32 crypt32 bcrypt)
elseif(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(lumora_pluto_soup PUBLIC Threads::Threads)
    if(NOT ANDROID)
        target_link_libraries(lumora_pluto_soup PUBLIC resolv)
    endif()
endif()

file(GLOB PLUTO_VM_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(REMOVE_ITEM PLUTO_VM_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/lua.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/luac.cpp")

add_library(lumora_pluto STATIC ${PLUTO_VM_SOURCES})
target_include_directories(lumora_pluto SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vendor/Soup")
target_link_libraries(lumora_pluto PUBLIC lumora_pluto_soup)
set_target_properties(lumora_pluto PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_STANDARD 20
    CXX_VISIBILITY_PRESET hidden)
if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_compile_definitions(lumora_pluto PRIVATE LUA_USE_LINUX)
elseif(APPLE)
    target_compile_definitions(lumora_pluto PRIVATE LUA_USE_MACOSX)
endif()
if(MSVC)
    target_compile_definitions(lumora_pluto PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(lumora_pluto PRIVATE /W0 /O2)
else()
    target_compile_options(lumora_pluto PRIVATE -w -O3)
endif()
