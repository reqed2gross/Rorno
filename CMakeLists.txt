cmake_minimum_required(VERSION 3.21)
project(RornoNative VERSION 2.4 LANGUAGES CXX)

if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(RORNO_ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets" "UiverseMediaPlayerWin32.cpp")

add_executable(Rorno WIN32
    include/RornoTypes.hpp
    include/RornoCore.hpp
    src/RornoCore.cpp
    src/media/MediaPlayer.cpp
    src/WinMain.cpp
 "UiverseMediaPlayerWin32.cpp")

if(WIN32 AND EXISTS "${RORNO_ASSETS_DIR}/rorno.rc")
    target_sources(Rorno PRIVATE "${RORNO_ASSETS_DIR}/rorno.rc" "UiverseMediaPlayerWin32.cpp")
endif()

target_include_directories(Rorno PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(Rorno PRIVATE
    winhttp
    mfplat
    mfreadwrite
    mfuuid
    d2d1
    dwrite
    windowscodecs
    shlwapi
    ole32
    dwmapi
    shell32
    user32
    gdi32
)

if(MSVC)
    target_compile_options(Rorno PRIVATE /W4 /permissive- /utf-8)
elseif(MINGW)
    target_link_options(Rorno PRIVATE -municode)
endif()

# Копируем папку assets рядом с собранным .exe, чтобы относительные пути
# assets/rorno.ico и assets/rorno.png работали при любом запуске.
if(EXISTS "${RORNO_ASSETS_DIR}")
    add_custom_command(TARGET Rorno POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${RORNO_ASSETS_DIR}"
            "$<TARGET_FILE_DIR:Rorno>/assets"
        COMMENT "Copying assets next to Rorno.exe"
    )
endif()
