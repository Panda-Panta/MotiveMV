cmake_minimum_required(VERSION 3.20)
project(MotiveMVStudio VERSION 1.2.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(MotiveMVStudio WIN32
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

set_target_properties(MotiveMVStudio PROPERTIES OUTPUT_NAME "Motive MV Studio")
target_compile_definitions(MotiveMVStudio PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

if(MINGW)
    target_compile_options(MotiveMVStudio PRIVATE -O3 -march=native -Wall -Wextra -Wno-unused-parameter)
    target_link_options(MotiveMVStudio PRIVATE -municode -static-libgcc -static-libstdc++ -static -lpthread)
endif()

target_link_libraries(MotiveMVStudio PRIVATE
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
