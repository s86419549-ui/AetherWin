cmake_minimum_required(VERSION 3.20)
project(AetherWin LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(AETHERWIN_BUILD_TESTS "Build AetherWin automated tests" ON)

# Unicorn Engine v2 configuration (x86/x86_64 only, static library, no Unicorn tests)
set(UNICORN_ARCH "x86" CACHE STRING "Enabled unicorn architectures" FORCE)
set(UNICORN_BUILD_TESTS OFF CACHE BOOL "Build unicorn tests" FORCE)
set(UNICORN_INSTALL OFF CACHE BOOL "Enable unicorn installation" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared instead of static library" FORCE)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/unicorn/CMakeLists.txt")
    add_subdirectory(third_party/unicorn)
else()
    message(FATAL_ERROR "third_party/unicorn not found. Please clone Unicorn v2.1.1 into third_party/unicorn.")
endif()

add_subdirectory(core)

if(AETHERWIN_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
