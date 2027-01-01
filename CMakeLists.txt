cmake_minimum_required(VERSION 3.20)
project(MotiveMV LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(MotiveMV WIN32
    src/main.cpp
    src/audio_metadata.cpp
    src/audio_analyzer.cpp
    src/audio_player.cpp
    src/lyrics.cpp
    src/preset_store.cpp
    src/modern_controls.cpp
    src/gpu_renderer.cpp
    src/video_exporter.cpp
    src/app_window.cpp
    src/app.rc
)

target_compile_definitions(MotiveMV PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

if(MINGW)
    target_compile_options(MotiveMV PRIVATE -O3 -march=native -Wall -Wextra -Wno-unused-parameter)
    target_link_options(MotiveMV PRIVATE -municode -static-libgcc -static-libstdc++ -static -lpthread)
endif()

target_link_libraries(MotiveMV PRIVATE
    d3d11
    dxgi
    d3dcompiler_47
    d2d1
    dwrite
    windowscodecs
    dwmapi
    uxtheme
    comctl32
    comdlg32
    shell32
    shlwapi
    ole32
    uuid
    gdi32
    gdiplus
    winmm
    user32
)
