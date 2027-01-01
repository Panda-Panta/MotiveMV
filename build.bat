@echo off
setlocal
if not exist build mkdir build

echo [Motive MV Studio] Compiling application icon and version resource...
windres src/app.rc -O coff -o build/app_icon.o
if %errorlevel% neq 0 (
    echo [Motive MV Studio] Resource compile FAILED!
    exit /b %errorlevel%
)

echo [Motive MV Studio] Compiling with MinGW64 g++ (C++20, -O3, Direct3D 11 + Direct2D/DirectWrite)...
g++ -std=c++20 -O3 -march=native -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -municode -mwindows -Wall -Wextra -Wno-unused-parameter src/main.cpp src/audio_metadata.cpp src/audio_analyzer.cpp src/audio_player.cpp src/lyrics.cpp src/preset_store.cpp src/modern_controls.cpp src/gpu_renderer.cpp src/video_exporter.cpp src/app_window.cpp build/app_icon.o -o "build/Motive MV Studio.exe" -static -ld3d11 -ldxgi -ld3dcompiler_47 -ld2d1 -ldwrite -lwindowscodecs -ldwmapi -luxtheme -lcomctl32 -lcomdlg32 -lshell32 -lshlwapi -lole32 -luuid -lgdi32 -lgdiplus -lwinmm -luser32

if %errorlevel% neq 0 (
    echo [Motive MV Studio] Build FAILED!
    exit /b %errorlevel%
)
echo [Motive MV Studio] Build SUCCESS: build\Motive MV Studio.exe
endlocal
