cmake_minimum_required(VERSION 3.21)
project(RornoNative VERSION 2.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(Rorno WIN32
    include/RornoTypes.hpp
    include/RornoCore.hpp
    src/RornoCore.cpp
    src/WinMain.cpp
)

target_include_directories(Rorno PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

if(MSVC)
    target_compile_options(Rorno PRIVATE /W4 /permissive- /utf-8)
    target_link_libraries(Rorno PRIVATE
        winhttp
        d2d1
        dwrite
        windowscodecs
        ole32
        shell32
        user32
        gdi32
    )
endif()