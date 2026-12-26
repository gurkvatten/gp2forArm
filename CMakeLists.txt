cmake_minimum_required(VERSION 3.20)
project(gp2forArm VERSION 0.9.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(UNICORN REQUIRED IMPORTED_TARGET unicorn)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)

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
target_link_libraries(gp2_core PUBLIC
    PkgConfig::UNICORN
    PkgConfig::SDL2
)
target_compile_options(gp2_core PRIVATE -Wall -Wextra -Wpedantic)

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
