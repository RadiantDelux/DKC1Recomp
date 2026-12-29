# iOS app: the same SDL host as Linux and Windows (runner/sdl_host.c), with
# SDL2 built statically for iOS, SDL's Metal renderer presenting, the SNES
# touch pad, Lua mods, game modes and online play. Built on Linux with the
# iPhoneOS SDK that `xtool setup` extracts (build_ios_linux.sh, docs/IOS.md).
enable_language(OBJC)

# The engine's shell-based ROM launcher does not exist on iOS (no popen).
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

if(TARGET dkc1_lua)
    # Lua's os.execute: iOS has no system().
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

add_executable(dkc1_ios MACOSX_BUNDLE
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
    runner/ios/ios_file_picker.m
    runner/ios/ios_safe_area.m
    ${DKC1_TOUCH_SOURCES})
target_include_directories(dkc1_ios PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/runner
    ${CMAKE_CURRENT_SOURCE_DIR}/recomp
    ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
    ${SNESRECOMP_ROOT}/runner/src/desktop)
# No SDL_MAIN_HANDLED: SDL2main starts UIKit and calls the host's main.
target_compile_definitions(dkc1_ios PRIVATE
    DKC1_IOS=1
    SNESRECOMP_SDL3=0
    SNESRECOMP_TRACE=0
    SNESRECOMP_REVERSE_DEBUG=0
    SNESRECOMP_EXTERNAL_RAM_ROUTINE_GUARDS=1
    SYSTEM_VOLUME_MIXER_AVAILABLE=0
    DKC1_BUILD_COMMIT="${DKC1_BUILD_COMMIT}"
    DKC1_BUILD_CONFIG="ios-${PROJECT_VERSION}")
target_compile_options(dkc1_ios PRIVATE -Wno-unused-function)
set_source_files_properties(runner/ios/ios_file_picker.m runner/ios/ios_safe_area.m PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_link_libraries(dkc1_ios PRIVATE ${SNESRECOMP_RUNNER_LIBRARIES}
    SDL2::SDL2main SDL2::SDL2-static
    "-framework UIKit" "-framework Foundation" "-framework CoreGraphics"
    "-framework QuartzCore" "-framework Metal" "-framework AVFoundation"
    "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreHaptics"
    "-framework CoreMotion" "-framework GameController" "-framework CoreBluetooth"
    "-framework OpenGLES" "-framework UniformTypeIdentifiers")
# SDL2 predates UIKit scenes, and iOS 27 terminates a scene-less app whose
# binary says it was linked against the iOS 27 SDK or newer
# (_UIApplicationEvaluateRuntimeIssueForNoSceneLifecycleAdoption). Until the
# host adopts UIScene (SDL3), the binary records an older SDK version so UIKit
# keeps the app-delegate lifecycle. Set to an empty string to keep the real
# SDK version.
set(DKC1_IOS_LINKED_SDK_VERSION "18.0" CACHE STRING
    "SDK version recorded in the iOS binary (empty: the real SDK)")
if(DKC1_IOS_LINKED_SDK_VERSION)
    target_link_options(dkc1_ios PRIVATE
        "LINKER:-platform_version,ios,${CMAKE_OSX_DEPLOYMENT_TARGET},${DKC1_IOS_LINKED_SDK_VERSION}")
endif()
dkc1_bundle_mods(dkc1_ios $<TARGET_BUNDLE_CONTENT_DIR:dkc1_ios>)
# RetroAchievements needs libcurl, which iOS lacks: left out for now.

set_target_properties(dkc1_ios PROPERTIES
    OUTPUT_NAME DKC1Recomp
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/assets/ios/Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.flat2vr.dkc1recomp.ios"
    MACOSX_BUNDLE_BUNDLE_NAME DKC1Recomp
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")

# Licences inside the app.
foreach(notice IN ITEMS LICENSE THIRD_PARTY_NOTICES.md snesrecomp/LICENSE
        snesrecomp/THIRD_PARTY_ATTRIBUTION.md third_party/touch-art/LICENSE)
    string(REPLACE "/" "-" notice_name "${notice}")
    add_custom_command(TARGET dkc1_ios POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/${notice}"
            "$<TARGET_BUNDLE_CONTENT_DIR:dkc1_ios>/Licenses/${notice_name}"
        VERBATIM)
endforeach()
