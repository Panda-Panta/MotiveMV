@echo off
setlocal EnableDelayedExpansion

cd /d "%~dp0"

echo [MotiveMV] Step 1/3: Building latest release binary...
call build.bat
if %errorlevel% neq 0 (
    echo [MotiveMV] Build failed, aborting package.
    exit /b %errorlevel%
)

set "FFMPEG_EXE="
set "FFPROBE_EXE="
for /f "delims=" %%I in ('where ffmpeg.exe 2^>nul') do if not defined FFMPEG_EXE set "FFMPEG_EXE=%%I"
for /f "delims=" %%I in ('where ffprobe.exe 2^>nul') do if not defined FFPROBE_EXE set "FFPROBE_EXE=%%I"

if not defined FFMPEG_EXE (
    echo [MotiveMV] ERROR: ffmpeg.exe not found in PATH!
    exit /b 1
)
if not defined FFPROBE_EXE (
    echo [MotiveMV] ERROR: ffprobe.exe not found in PATH!
    exit /b 1
)

for %%F in ("%FFMPEG_EXE%") do set "FF_DIR=%%~dpF"

set "REL_ROOT=release"
set "PKG_DIR=%REL_ROOT%\MotiveMV Studio"
set "ZIP_FILE=%REL_ROOT%\MotiveMV_Studio_Win64_Portable.zip"

echo [MotiveMV] Step 2/3: Assembling portable folder "%PKG_DIR%"...
if exist "%PKG_DIR%" rmdir /s /q "%PKG_DIR%"
mkdir "%PKG_DIR%"
mkdir "%PKG_DIR%\presets"

copy /y "build\MotiveMV.exe" "%PKG_DIR%\MotiveMV.exe" >nul
copy /y "%FFMPEG_EXE%" "%PKG_DIR%\ffmpeg.exe" >nul
copy /y "%FFPROBE_EXE%" "%PKG_DIR%\ffprobe.exe" >nul
copy /y "README.md" "%PKG_DIR%\README.md" >nul

rem Copy any adjacent DLLs automatically if FFmpeg is a shared build
if exist "%FF_DIR%*.dll" (
    copy /y "%FF_DIR%*.dll" "%PKG_DIR%\" >nul
)

echo [MotiveMV] Step 3/3: Creating portable zip "%ZIP_FILE%"...
if exist "%ZIP_FILE%" del /f /q "%ZIP_FILE%"
powershell -NoProfile -Command "Compress-Archive -Path '%PKG_DIR%' -DestinationPath '%ZIP_FILE%' -CompressionLevel Optimal"
if %errorlevel% neq 0 (
    echo [MotiveMV] Zip creation FAILED!
    exit /b %errorlevel%
)

echo [MotiveMV] Portable release READY:
echo   Folder: %CD%\%PKG_DIR%
echo   Zip   : %CD%\%ZIP_FILE%
endlocal
