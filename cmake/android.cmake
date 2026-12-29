# Android app: the same SDL host as Linux, Windows and iOS (runner/sdl_host.c)
# built as libmain.so, the library SDL's Java activity (org.libsdl.app) loads
# and whose SDL_main it runs. SDL2 is built statically into it; SDL's OpenGL
# ES 2 renderer presents, the SNES touch pad plays, Lua mods, game modes and
# online play work. Packaged by build_android_linux.sh (docs/ANDROID.md).

# The engine's shell-based ROM launcher has no place on Android (no popen
# file dialogs); the host picks the ROM with the system document picker.
list(REMOVE_ITEM DKC1_ENGINE_SOURCES
    "${SNESRECOMP_ROOT}/runner/src/launcher.c"
    "${SNESRECOMP_ROOT}/runner/src/launcher_cache.c"
    "${SNESRECOMP_ROOT}/runner/src/launcher_picker.c")

include(FetchContent)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL_STATIC_PIC ON CACHE BOOL "" FORCE)
FetchContent_Declare(SDL2 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG c98c4fbff6d8f3016a3ce6685bf8f43433c3efcc)
FetchContent_MakeAvailable(SDL2)
# build_android_linux.sh compiles SDL's Java classes from this same checkout.
set(DKC1_SDL2_SOURCE_DIR "${sdl2_SOURCE_DIR}" CACHE INTERNAL "")
file(WRITE "${CMAKE_BINARY_DIR}/sdl2_source_dir.txt" "${sdl2_SOURCE_DIR}")

if(TARGET dkc1_lua)
    # Lua's os.execute: no shell for apps.
    target_compile_definitions(dkc1_lua PRIVATE LUA_USE_IOS)
endif()

# The OpenGL presenter's shaders, generated from the Metal source as on
# Linux and Windows; windows_graphics.c turns them into GLSL ES 3.00.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate_windows_shaders.py
        ${CMAKE_CURRENT_SOURCE_DIR}/runner/macos_graphics.metal
        ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
    DEPENDS scripts/generate_windows_shaders.py runner/macos_graphics.metal VERBATIM)

add_library(main SHARED
    ${DKC1_ENGINE_SOURCES}
    ${DKC1_SNESRECOMP_GEN_SOURCES}
    ${DKC1_RUNNER_SOURCES}
    runner/headless_host.c
    runner/dkc1_haptics.c
    runner/dkc1_msu1.c
    runner/desktop_audio_rate.c
    runner/desktop_rewind.c
    runner/desktop_input.c
    runner/desktop_refresh.c
    runner/desktop_crt.c
    runner/desktop_filter.c
    runner/desktop_graphics.c
    runner/linux_platform.c
    runner/sdl_host.c
    runner/windows_graphics.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
    runner/dkc1_title_scene.c
    runner/android/android_bridge.c
    ${DKC1_TOUCH_SOURCES})
target_include_directories(main PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/runner
    ${CMAKE_CURRENT_SOURCE_DIR}/recomp
    ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
    ${SNESRECOMP_ROOT}/runner/src/desktop)
target_compile_definitions(main PRIVATE
    DKC1_ANDROID=1
    SNESRECOMP_SDL3=0
    SNESRECOMP_TRACE=0
    SNESRECOMP_REVERSE_DEBUG=0
    SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1
    SYSTEM_VOLUME_MIXER_AVAILABLE=0
    DKC1_BUILD_COMMIT="${DKC1_BUILD_COMMIT}"
    DKC1_BUILD_CONFIG="android-${PROJECT_VERSION}")
target_compile_options(main PRIVATE -Wno-unused-function)
# SDL's JNI entry points (JNI_OnLoad, the nativeXxx callbacks of its Java
# classes) are found by name at run time, so the whole archive is kept.
target_link_libraries(main PRIVATE ${SNESRECOMP_RUNNER_LIBRARIES}
    SDL2::SDL2main
    -Wl,--whole-archive SDL2::SDL2-static -Wl,--no-whole-archive
    log android GLESv3 EGL OpenSLES m
    # SDL's HIDAPI driver is C++: its runtime, linked statically.
    c++_static c++abi)
target_link_options(main PRIVATE "LINKER:-z,max-page-size=16384")
dkc1_enable_lua_mods(main)
# RetroAchievements needs libcurl: left out on Android for now.
