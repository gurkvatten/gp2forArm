cmake_minimum_required(VERSION 3.20)
project(gp2forArm VERSION 0.9.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(ANDROID)
    include(FetchContent)

    # Fetch SDL2 for Android (arm64-v8a)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        sdl2
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG release-2.30.11
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(sdl2)

    # Fetch Unicorn Engine (x86-only JIT target for arm64-v8a Android)
    set(UNICORN_ARCH "x86" CACHE STRING "" FORCE)
    set(UNICORN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(UNICORN_INSTALL OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        unicorn
        GIT_REPOSITORY https://github.com/unicorn-engine/unicorn.git
        GIT_TAG 2.1.4
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(unicorn)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(UNICORN REQUIRED IMPORTED_TARGET unicorn)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
endif()

add_library(gp2_core STATIC
    src/config.cpp
    src/le_loader.cpp
    src/vm.cpp
    src/dpmi_hle.cpp
    src/dos_hle.cpp
    src/video.cpp
    src/cockpit.cpp
    src/upscaler.cpp
    src/input.cpp
    src/audio.cpp
)

target_include_directories(gp2_core PUBLIC src)
if(ANDROID)
    target_link_libraries(gp2_core PUBLIC
        unicorn
        SDL2-static
        log
        android
    )
else()
    target_link_libraries(gp2_core PUBLIC
        PkgConfig::UNICORN
        PkgConfig::SDL2
    )
endif()
target_compile_options(gp2_core PRIVATE -Wall -Wextra -Wpedantic)

if(ANDROID)
    # Android SDLActivity loads libmain.so
    add_library(main SHARED src/main.cpp)
    target_link_libraries(main PRIVATE gp2_core SDL2main)
    target_compile_options(main PRIVATE -Wall -Wextra -Wpedantic)
else()
    # CLI executable: build/gp2forArm
    add_executable(gp2forArm src/main.cpp)
    target_link_libraries(gp2forArm PRIVATE gp2_core)
    target_compile_options(gp2forArm PRIVATE -Wall -Wextra -Wpedantic)

    # Clickable macOS .app bundle: build/app/gp2forArm.app
    if(APPLE)
        add_executable(gp2forArm_app MACOSX_BUNDLE src/main.cpp)
        target_link_libraries(gp2forArm_app PRIVATE gp2_core)
        target_compile_options(gp2forArm_app PRIVATE -Wall -Wextra -Wpedantic)
        set_target_properties(gp2forArm_app PROPERTIES
            OUTPUT_NAME "gp2forArm"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/cmake/Info.plist.in"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.gurkvatten.gp2forArm"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        )
    endif()
endif()
