# Emscripten / WebAssembly build configuration for Lumora (Phase 4: Web).
# Usage: emcmake cmake -B build/web -DLUMORA_BUILD_APP=OFF -DLUMORA_BUILD_TESTS=OFF -DLUMORA_BUILD_STANDALONE_PLAYER=ON

option(LUMORA_WEB_PTHREADS "Enable Emscripten pthreads (requires COOP/COEP headers)" OFF)

set(LUMORA_BUILD_APP OFF CACHE BOOL "Qt 6 applications are not built on Emscripten" FORCE)
set(LUMORA_WITH_WEBGPU ON CACHE BOOL "Use WebGPU on Emscripten" FORCE)
set(LUMORA_BUILD_STANDALONE_PLAYER ON CACHE BOOL "Build lumora-player for Web" FORCE)
set(LUMORA_SHARED_MODULES OFF CACHE BOOL "WebAssembly links modules statically" FORCE)

# Single-threaded Jolt Physics on Web unless pthreads are explicitly enabled.
if(NOT LUMORA_WEB_PTHREADS)
    add_compile_definitions(JPH_DISABLE_TEMP_ALLOCATOR_THREAD_CHECK=1)
endif()

add_compile_options(-fexceptions)
add_link_options(
    -fexceptions
    -sUSE_WEBGPU=1
    -sALLOW_MEMORY_GROWTH=1
    -sEXIT_RUNTIME=0
    -sNO_DISABLE_EXCEPTION_CATCHING
    "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','FS']"
)

if(LUMORA_WEB_PTHREADS)
    add_compile_options(-pthread)
    add_link_options(-pthread -sPTHREAD_POOL_SIZE=4)
endif()
