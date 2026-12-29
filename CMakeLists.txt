cmake_minimum_required(VERSION 3.20)

project(dkc1_port
    VERSION 0.1.0
    DESCRIPTION "Native PC recompilation of Donkey Kong Country"
    LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Strict C11 hides POSIX declarations (popen, readlink) in glibc headers.
    add_compile_definitions(_GNU_SOURCE)
endif()

execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE DKC1_BUILD_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT DKC1_BUILD_COMMIT)
    set(DKC1_BUILD_COMMIT "nogit")
endif()

if(WIN32)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    include(FetchContent)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL2 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG c98c4fbff6d8f3016a3ce6685bf8f43433c3efcc)
    FetchContent_MakeAvailable(SDL2)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(miniz GIT_REPOSITORY https://github.com/richgel999/miniz.git
        GIT_TAG 293d4db1b7d0ffee9756d035b9ac6f7431ef8492)
    FetchContent_MakeAvailable(miniz)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate_windows_shaders.py
            ${CMAKE_CURRENT_SOURCE_DIR}/runner/macos_graphics.metal
            ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
        DEPENDS scripts/generate_windows_shaders.py runner/macos_graphics.metal VERBATIM)
endif()

if(NOT DEFINED SNESRECOMP_ROOT)
    set(SNESRECOMP_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/snesrecomp)
endif()
if((APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
   AND NOT DEFINED SNESRECOMP_SDL_BACKEND)
    # The DKC1 macOS frontend currently uses SDL2's queued-audio API. Keep
    # this project on the engine's explicit compatibility backend until its
    # SDL3 audio-stream equivalent is implemented and validated.
    set(SNESRECOMP_SDL_BACKEND "SDL2" CACHE STRING
        "Desktop SDL backend (SDL3 or SDL2)")
endif()
set(DKC1_SNESRECOMP_GEN_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/generated/snesrecomp" CACHE PATH
    "Directory containing private generated snesrecomp C sources")
if(NOT EXISTS "${SNESRECOMP_ROOT}/runner/runner.cmake")
    message(FATAL_ERROR
        "snesrecomp is not initialized; run git submodule update --init --recursive")
endif()
include(${SNESRECOMP_ROOT}/runner/runner.cmake)

file(GLOB DKC1_SNESRECOMP_GEN_SOURCES CONFIGURE_DEPENDS
    "${DKC1_SNESRECOMP_GEN_DIR}/*.c")
if(NOT DKC1_SNESRECOMP_GEN_SOURCES)
    message(FATAL_ERROR
        "No private generated sources found; run scripts/generate_snesrecomp.py first")
endif()

set(DKC1_RUNNER_SOURCES
    runner/desktop_sram.c
    runner/dkc1_game.c
    runner/dkc1_video.c
    runner/dkc1_baby_kong.c
    runner/dkc1_baby_kong_animation.c
    runner/dkc1_baby_kong_movement.c
    runner/dkc1_dixie_mod.c
    runner/dkc1_margin_proxy.c
    runner/dkc1_ws_trace.c
    runner/input_playback.c
    runner/wram_dump.c
    runner/dkc1_script.c
    runner/dkc1_debug_dump.c
    runner/dkc1_flight_recorder.c
    runner/dkc1_blank_scan.c
    runner/dkc1_invariant_monitor.c
    runner/verified_rom.c)

# SNES touch controls of the SDL hosts (docs/TOUCH_CONTROLS.md); the iOS
# button model is shared.
set(DKC1_TOUCH_SOURCES runner/dkc1_touch.c runner/dkc1_touch_art.c
    runner/ios/ios_touch_button.c)

# DKC1 supplies its own lightweight keybind/report host adapters. The shared
# desktop implementations depend on the larger launcher/config UI used by
# other games and are not part of either DKC1 frontend.
set(DKC1_ENGINE_SOURCES ${SNESRECOMP_RUNNER_SOURCES})
list(REMOVE_ITEM DKC1_ENGINE_SOURCES
    "${SNESRECOMP_ROOT}/runner/src/keybinds.c"
    "${SNESRECOMP_ROOT}/runner/src/host_report.c")

if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT ANDROID)
add_executable(dkc1_snesrecomp_headless
    ${DKC1_ENGINE_SOURCES}
    ${DKC1_SNESRECOMP_GEN_SOURCES}
    ${DKC1_RUNNER_SOURCES}
    runner/headless_host.c
    runner/headless_main.c)
target_include_directories(dkc1_snesrecomp_headless PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/runner
    ${CMAKE_CURRENT_SOURCE_DIR}/recomp
    ${SNESRECOMP_RUNNER_INCLUDE_DIRS})
target_compile_definitions(dkc1_snesrecomp_headless PRIVATE
    SNESRECOMP_TRACE=0
    SNESRECOMP_REVERSE_DEBUG=0
    SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1
    SYSTEM_VOLUME_MIXER_AVAILABLE=0)
if(MSVC)
    # Do not use /MP here. This generated-source workload has reproduced an
    # MSVC race where cl.exe returns before every bank object is available to
    # the immediately following link. A serial compile is slower but reliable.
    target_compile_options(dkc1_snesrecomp_headless PRIVATE /W0)
    target_compile_definitions(dkc1_snesrecomp_headless PRIVATE
        _CRT_SECURE_NO_WARNINGS)
endif()
target_link_libraries(dkc1_snesrecomp_headless PRIVATE
    ${SNESRECOMP_RUNNER_LIBRARIES})
endif()

# Lua mods (docs/LUA_MODS.md). Lua 5.5.1 is bundled in third_party/lua and
# built as a static library on every platform; DKC1_USE_SYSTEM_LUA links the
# system Lua 5.4/5.5 through pkg-config instead. With DKC1_LUA_MODS=OFF the
# hosts build with no-op stubs.
option(DKC1_LUA_MODS "Build the Lua mod system" ON)
option(DKC1_USE_SYSTEM_LUA "Use the system Lua (pkg-config) instead of third_party/lua" OFF)
if(DKC1_LUA_MODS)
    if(DKC1_USE_SYSTEM_LUA)
        find_package(PkgConfig REQUIRED)
        pkg_search_module(DKC1_LUA REQUIRED IMPORTED_TARGET lua lua5.5 lua5.4 lua55 lua54)
        set(DKC1_LUA_LIBRARY PkgConfig::DKC1_LUA)
        message(STATUS "DKC1 Lua mods: system Lua ${DKC1_LUA_VERSION}")
    else()
        file(GLOB DKC1_LUA_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/src/*.c")
        add_library(dkc1_lua STATIC ${DKC1_LUA_SOURCES})
        target_include_directories(dkc1_lua PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/src)
        if(UNIX)
            target_compile_definitions(dkc1_lua PRIVATE LUA_USE_POSIX)
            target_link_libraries(dkc1_lua PUBLIC m)
        endif()
        if(MSVC)
            target_compile_options(dkc1_lua PRIVATE /W0)
            target_compile_definitions(dkc1_lua PRIVATE _CRT_SECURE_NO_WARNINGS)
        endif()
        set(DKC1_LUA_LIBRARY dkc1_lua)
        message(STATUS "DKC1 Lua mods: bundled Lua 5.5.1")
    endif()
endif()
# Built-in game modes (game_modes/<id>/main.lua plus its pictures) are
# compiled into the executable; see docs/LUA_MODS.md "Game modes".
file(GLOB DKC1_GAME_MODE_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/game_modes/*/*.lua
    ${CMAKE_CURRENT_SOURCE_DIR}/game_modes/*/*.png)
# The file list, rewritten only when it changes: a removed file then
# rebuilds the header too (a deleted dependency alone would not).
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.list
    CONTENT "${DKC1_GAME_MODE_FILES}\n")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.h
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/game_modes
        -DOUT=${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.h
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_game_modes.cmake
    DEPENDS cmake/embed_game_modes.cmake ${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.list
        ${DKC1_GAME_MODE_FILES} VERBATIM)
function(dkc1_enable_lua_mods target)
    if(DKC1_LUA_MODS)
        target_sources(${target} PRIVATE runner/dkc1_mods.c runner/dkc1_mods_vorbis.c
            ${CMAKE_CURRENT_BINARY_DIR}/dkc1_game_modes.h
            runner/dkc1_spawn.c runner/dkc1_net.c runner/dkc1_coop_world.c runner/dkc1_ghost.c
            runner/dkc1_screens.c runner/dkc1_menu_art.c
            runner/dkc1_game_font.c runner/dkc1_dk64_assets.c)
        if(WIN32)
            target_link_libraries(${target} PRIVATE ws2_32)
        endif()
        target_include_directories(${target} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_definitions(${target} PRIVATE DKC1_HAVE_LUA=1)
        target_link_libraries(${target} PRIVATE ${DKC1_LUA_LIBRARY})
    endif()
endfunction()
# Desktop hosts: the example mods go where SDL_GetBasePath() points (next to
# the executable, or Contents/Resources in the macOS bundle), disabled until
# picked in the Mods menu.
function(dkc1_bundle_mods target destination)
    dkc1_enable_lua_mods(${target})
    if(DKC1_LUA_MODS)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${CMAKE_CURRENT_SOURCE_DIR}/mods ${destination}/mods
            VERBATIM)
    endif()
endfunction()
if(TARGET dkc1_snesrecomp_headless)
    dkc1_enable_lua_mods(dkc1_snesrecomp_headless)
endif()

# RetroAchievements for the desktop hosts (docs/RETROACHIEVEMENTS.md).
# rcheevos is vendored in third_party/rcheevos. HTTP uses libcurl, or WinHTTP
# on Windows. The headless runner never includes it.
option(DKC1_RETROACHIEVEMENTS "Build RetroAchievements into the desktop hosts" ON)
function(dkc1_enable_achievements target)
    if(NOT DKC1_RETROACHIEVEMENTS)
        return()
    endif()
    if(NOT WIN32)
        find_package(CURL QUIET)
        if(NOT CURL_FOUND)
            message(WARNING "libcurl not found: ${target} builds without RetroAchievements")
            return()
        endif()
    endif()
    set(dir ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rcheevos)
    if(NOT TARGET dkc1_rcheevos)
        file(GLOB rc_sources ${dir}/src/*.c ${dir}/src/rapi/*.c
            ${dir}/src/rcheevos/*.c)
        add_library(dkc1_rcheevos STATIC ${rc_sources} ${dir}/src/rhash/md5.c)
        target_include_directories(dkc1_rcheevos PUBLIC ${dir}/include ${dir}/src)
        if(MSVC)
            target_compile_options(dkc1_rcheevos PRIVATE /W0)
            target_compile_definitions(dkc1_rcheevos PRIVATE _CRT_SECURE_NO_WARNINGS)
        else()
            target_compile_options(dkc1_rcheevos PRIVATE -w)
        endif()
    endif()
    target_sources(${target} PRIVATE runner/dkc1_achievements.c)
    target_compile_definitions(${target} PRIVATE DKC1_HAVE_RCHEEVOS=1)
    target_link_libraries(${target} PRIVATE dkc1_rcheevos)
    if(WIN32)
        target_link_libraries(${target} PRIVATE winhttp)
        if(MINGW)
            # rc_client's clock uses clock_gettime, which MinGW takes from
            # winpthread: link it statically so no extra DLL ships.
            target_link_libraries(${target} PRIVATE -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
        endif()
    else()
        target_link_libraries(${target} PRIVATE CURL::libcurl)
    endif()
endfunction()

# iOS: the SDL host as an app bundle (docs/IOS.md, built on Linux by
# build_ios_linux.sh). Nothing below this point applies to it.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    include(cmake/ios.cmake)
    return()
endif()

# Android: the SDL host as libmain.so for SDL's Java activity (docs/ANDROID.md,
# packaged into an APK by build_android_linux.sh). Nothing below applies.
if(ANDROID)
    include(cmake/android.cmake)
    return()
endif()

if(APPLE)
    enable_language(OBJC)
    add_executable(test_macos_graphics tests/test_macos_graphics.m
        runner/macos_graphics.m runner/desktop_graphics.c runner/desktop_crt.c)
    target_include_directories(test_macos_graphics PRIVATE runner)
    target_link_libraries(test_macos_graphics PRIVATE "-framework Foundation" "-framework Metal")

    if(NOT SNESRECOMP_SDL_BACKEND STREQUAL "SDL2")
        message(FATAL_ERROR
            "The DKC1 macOS frontend currently requires "
            "-DSNESRECOMP_SDL_BACKEND=SDL2")
    endif()

    add_executable(dkc1_macos MACOSX_BUNDLE
        ${DKC1_ENGINE_SOURCES}
        ${DKC1_SNESRECOMP_GEN_SOURCES}
        ${DKC1_RUNNER_SOURCES}
        assets/macos/DKC1Recomp.icns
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
        runner/macos_graphics.m
        runner/macos_graphics.metal
        runner/macos_pause_menu.m
        runner/macos_controls.m
        runner/sdl_host.c runner/dkc1_bots.c runner/dkc1_bot_search.c
        runner/dkc1_title_scene.c
        ${DKC1_TOUCH_SOURCES}
        runner/macos_metal_presenter.m
        runner/macos_file_picker.m)
    set_source_files_properties(runner/macos_graphics.metal PROPERTIES
        HEADER_FILE_ONLY TRUE MACOSX_PACKAGE_LOCATION "Resources")
    set_source_files_properties(assets/macos/DKC1Recomp.icns PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources")
    target_include_directories(dkc1_macos PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/runner
        ${CMAKE_CURRENT_SOURCE_DIR}/recomp
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
        ${SNESRECOMP_ROOT}/runner/src/desktop)
    target_compile_definitions(dkc1_macos PRIVATE
        SNESRECOMP_TRACE=0
        SNESRECOMP_REVERSE_DEBUG=0
        SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1
        SYSTEM_VOLUME_MIXER_AVAILABLE=0
        DKC1_BUILD_COMMIT="${DKC1_BUILD_COMMIT}"
        DKC1_BUILD_CONFIG="macos")
    target_compile_options(dkc1_macos PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-Wno-unused-function>)
    target_link_libraries(dkc1_macos PRIVATE
        ${SNESRECOMP_RUNNER_LIBRARIES}
        "-framework AppKit"
        "-framework Metal"
        "-framework QuartzCore"
        "-framework UniformTypeIdentifiers")
    snesrecomp_target_sdl(dkc1_macos)
    dkc1_bundle_mods(dkc1_macos $<TARGET_BUNDLE_CONTENT_DIR:dkc1_macos>/Resources)
    set_target_properties(dkc1_macos PROPERTIES
        OUTPUT_NAME "DKC1Recomp"
        MACOSX_BUNDLE_BUNDLE_NAME "DKC1Recomp"
        MACOSX_BUNDLE_ICON_FILE "DKC1Recomp.icns"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.flat2vr.dkc1recomp"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(NOT SNESRECOMP_SDL_BACKEND STREQUAL "SDL2")
        message(FATAL_ERROR
            "The DKC1 Linux frontend currently requires "
            "-DSNESRECOMP_SDL_BACKEND=SDL2")
    endif()
    # Shares the macOS SDL host path without Metal: the Windows OpenGL
    # presenter (SDL_Renderer as fallback) presents, CLOCK_MONOTONIC paces,
    # and linux_platform.c supplies the UI hooks.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate_windows_shaders.py
            ${CMAKE_CURRENT_SOURCE_DIR}/runner/macos_graphics.metal
            ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
        DEPENDS scripts/generate_windows_shaders.py runner/macos_graphics.metal VERBATIM)
    add_executable(dkc1_linux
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
        runner/windows_graphics.c
        ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h
        runner/sdl_host.c runner/dkc1_bots.c runner/dkc1_bot_search.c runner/dkc1_title_scene.c
        ${DKC1_TOUCH_SOURCES})
    target_include_directories(dkc1_linux PRIVATE
        ${CMAKE_CURRENT_BINARY_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/runner
        ${CMAKE_CURRENT_SOURCE_DIR}/recomp
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
        ${SNESRECOMP_ROOT}/runner/src/desktop)
    target_compile_definitions(dkc1_linux PRIVATE
        SNESRECOMP_TRACE=0
        SNESRECOMP_REVERSE_DEBUG=0
        SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1
        SYSTEM_VOLUME_MIXER_AVAILABLE=0
        DKC1_BUILD_COMMIT="${DKC1_BUILD_COMMIT}"
        DKC1_BUILD_CONFIG="linux-${PROJECT_VERSION}")
    target_compile_options(dkc1_linux PRIVATE -Wno-unused-function)
    find_package(Threads REQUIRED)
    find_package(OpenGL REQUIRED)
    target_link_libraries(dkc1_linux PRIVATE
        ${SNESRECOMP_RUNNER_LIBRARIES} Threads::Threads m OpenGL::GL)
    snesrecomp_target_sdl(dkc1_linux)
    set_target_properties(dkc1_linux PROPERTIES OUTPUT_NAME DKC1Recomp)
    dkc1_bundle_mods(dkc1_linux $<TARGET_FILE_DIR:dkc1_linux>)
    dkc1_enable_achievements(dkc1_linux)
endif()

if(WIN32)
    set(DKC1_WINDOWS_HOST_SOURCES runner/headless_host.c runner/sdl_host.c runner/dkc1_bots.c runner/dkc1_bot_search.c ${DKC1_TOUCH_SOURCES}
        runner/dkc1_title_scene.c
        runner/dkc1_haptics.c runner/dkc1_msu1.c runner/desktop_audio_rate.c
        runner/desktop_rewind.c runner/desktop_input.c runner/desktop_refresh.c
        runner/desktop_crt.c runner/desktop_filter.c runner/desktop_graphics.c
        runner/windows_platform.c runner/windows_graphics.c runner/windows_music_pack.c
        ${CMAKE_CURRENT_BINARY_DIR}/windows_shaders.h)
    add_executable(dkc1_windows ${DKC1_ENGINE_SOURCES} ${DKC1_SNESRECOMP_GEN_SOURCES}
        ${DKC1_RUNNER_SOURCES} ${DKC1_WINDOWS_HOST_SOURCES})
    target_include_directories(dkc1_windows PRIVATE runner recomp
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS} ${CMAKE_CURRENT_BINARY_DIR})
    target_compile_definitions(dkc1_windows PRIVATE SDL_MAIN_HANDLED
        SNESRECOMP_TRACE=0 SNESRECOMP_REVERSE_DEBUG=0
        SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1 SYSTEM_VOLUME_MIXER_AVAILABLE=0
        _CRT_SECURE_NO_WARNINGS DKC1_BUILD_COMMIT="${DKC1_BUILD_COMMIT}"
        DKC1_BUILD_CONFIG="windows-${PROJECT_VERSION}")
    target_link_libraries(dkc1_windows PRIVATE ${SNESRECOMP_RUNNER_LIBRARIES}
        SDL2::SDL2 miniz opengl32 dwmapi comctl32 comdlg32 shell32 ole32 uuid gdi32)
    set_target_properties(dkc1_windows PROPERTIES OUTPUT_NAME DKC1Recomp WIN32_EXECUTABLE TRUE)
    dkc1_enable_achievements(dkc1_windows)
    dkc1_bundle_mods(dkc1_windows $<TARGET_FILE_DIR:dkc1_windows>)
    if(MSVC)
        target_link_options(dkc1_windows PRIVATE /ENTRY:mainCRTStartup)
    else()
        # MinGW cross builds: same console-less main() entry, static runtime.
        target_link_options(dkc1_windows PRIVATE -Wl,-e,mainCRTStartup -static-libgcc)
    endif()
    add_custom_command(TARGET dkc1_windows POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2>
            $<TARGET_FILE_DIR:dkc1_windows>)
    option(DKC1_BUILD_DIXIE_VARIANT "Build the optional Dixie SDL sibling" OFF)
    if(DKC1_BUILD_DIXIE_VARIANT)
        file(GLOB DKC1_DIXIE_GEN_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/generated/snesrecomp_dixie/*.c")
        if(NOT DKC1_DIXIE_GEN_SOURCES)
            message(FATAL_ERROR "Generate the private Dixie sources first; see docs/DIXIE_MOD.md")
        endif()
        add_executable(dkc1_windows_dixie ${DKC1_ENGINE_SOURCES}
            ${DKC1_DIXIE_GEN_SOURCES} ${DKC1_RUNNER_SOURCES} ${DKC1_WINDOWS_HOST_SOURCES})
        target_include_directories(dkc1_windows_dixie PRIVATE runner recomp/dixie recomp
            ${SNESRECOMP_RUNNER_INCLUDE_DIRS} ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_definitions(dkc1_windows_dixie PRIVATE SDL_MAIN_HANDLED
            DKC1_DIXIE_VARIANT=1 SNESRECOMP_TRACE=0 SNESRECOMP_REVERSE_DEBUG=0
            SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1 SYSTEM_VOLUME_MIXER_AVAILABLE=0
            _CRT_SECURE_NO_WARNINGS DKC1_BUILD_COMMIT="${DKC1_BUILD_COMMIT}"
            DKC1_BUILD_CONFIG="windows-dixie-${PROJECT_VERSION}")
        target_link_libraries(dkc1_windows_dixie PRIVATE ${SNESRECOMP_RUNNER_LIBRARIES}
            SDL2::SDL2 miniz opengl32 dwmapi comctl32 comdlg32 shell32 ole32 uuid gdi32)
        set_target_properties(dkc1_windows_dixie PROPERTIES
            OUTPUT_NAME dkc1_dixie_desktop WIN32_EXECUTABLE TRUE)
        target_link_options(dkc1_windows_dixie PRIVATE /ENTRY:mainCRTStartup)
        dkc1_bundle_mods(dkc1_windows_dixie $<TARGET_FILE_DIR:dkc1_windows_dixie>)
        add_custom_command(TARGET dkc1_windows_dixie POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2>
                $<TARGET_FILE_DIR:dkc1_windows_dixie>)
    endif()
    enable_testing()
    add_test(NAME windows_graphics COMMAND dkc1_windows --graphics-test)
    add_test(NAME windows_haptics COMMAND dkc1_windows --haptics-test)
    if(DKC1_BUILD_DIXIE_VARIANT)
        add_test(NAME windows_dixie_haptics COMMAND dkc1_windows_dixie --haptics-test)
    endif()
    set_tests_properties(windows_graphics PROPERTIES TIMEOUT 60)
    add_executable(test_windows_music tests/test_windows_music.c
        runner/windows_music_pack.c runner/dkc1_msu1.c)
    target_include_directories(test_windows_music PRIVATE runner)
    target_compile_definitions(test_windows_music PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(test_windows_music PRIVATE miniz ole32)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/music-test)
    add_test(NAME windows_music COMMAND test_windows_music ${CMAKE_CURRENT_BINARY_DIR}/music-test)
    add_test(NAME windows_platform COMMAND dkc1_windows --platform-test ${CMAKE_CURRENT_BINARY_DIR}/music-test)
    if(MSVC)
        set_source_files_properties(runner/windows_platform.c runner/windows_graphics.c
            runner/windows_music_pack.c PROPERTIES COMPILE_OPTIONS "/W4;/WX")
    endif()
endif()
