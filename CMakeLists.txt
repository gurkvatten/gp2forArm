cmake_minimum_required(VERSION 3.20)
project(gp2forArm VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(UNICORN REQUIRED IMPORTED_TARGET unicorn)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)

add_executable(gp2forArm
    src/main.cpp
    src/config.cpp
    src/le_loader.cpp
    src/vm.cpp
    src/dpmi_hle.cpp
    src/dos_hle.cpp
    src/video.cpp
    src/input.cpp
    src/audio.cpp
)

target_include_directories(gp2forArm PRIVATE src)
target_link_libraries(gp2forArm PRIVATE
    PkgConfig::UNICORN
    PkgConfig::SDL2
)

target_compile_options(gp2forArm PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)
