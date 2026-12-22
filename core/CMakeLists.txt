cmake_minimum_required(VERSION 3.20)
project(aetherwin_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(AETHERWIN_CORE_SOURCES
    src/cp932.cpp
    src/memory_manager.cpp
    src/cpu_engine.cpp
    src/pe_loader.cpp
    src/vfs.cpp
    src/image_decoder.cpp
    src/software_text_rasterizer.cpp
    src/headless_backends.cpp
    src/emulator.cpp
    src/hle/dispatcher.cpp
    src/hle/kernel32.cpp
    src/hle/crt.cpp
    src/hle/user32.cpp
    src/hle/gdi32.cpp
    src/hle/winmm.cpp
    src/hle/com_bridge.cpp
    src/hle/d3d_common.cpp
    src/hle/d3d9.cpp
    src/hle/d3dx9.cpp
    src/hle/d3d8.cpp
    src/hle/dsound.cpp
    src/hle/dinput8.cpp
    src/hle/xinput.cpp
)

add_library(aetherwin_core STATIC ${AETHERWIN_CORE_SOURCES})

target_include_directories(aetherwin_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(TARGET unicorn)
    target_link_libraries(aetherwin_core PUBLIC unicorn)
else()
    set(AETHERWIN_UNICORN_INCLUDE_DIR "" CACHE PATH "Path to Unicorn include directory")
    set(AETHERWIN_UNICORN_LIBRARY "" CACHE FILEPATH "Path to libunicorn.a")
    if(AETHERWIN_UNICORN_INCLUDE_DIR)
        target_include_directories(aetherwin_core PUBLIC "${AETHERWIN_UNICORN_INCLUDE_DIR}")
    endif()
    if(AETHERWIN_UNICORN_LIBRARY)
        target_link_libraries(aetherwin_core PUBLIC "${AETHERWIN_UNICORN_LIBRARY}")
    endif()
endif()

if(MSVC)
    target_compile_definitions(aetherwin_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(aetherwin_core PRIVATE /W4 /utf-8 /permissive-)
else()
    target_compile_options(aetherwin_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
