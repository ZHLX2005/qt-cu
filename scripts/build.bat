@echo off
REM Build VoiceChat: Qt 6.8.3 (MSVC2022 x64) + CMake + Ninja + MSVC 2022 Build Tools
REM 可用环境变量 QTDIR / VCVARS64 覆盖默认安装路径
setlocal

if not defined QTDIR set "QTDIR=C:\Qt\6.8.3\msvc2022_64"
if not defined VCVARS64 set "VCVARS64=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set "PATH=%QTDIR%\bin;%PATH%"

call "%VCVARS64%" >nul
if errorlevel 1 (
    echo [x] vcvars64.bat not found - MSVC environment init failed
    exit /b 1
)

cmake -S "%~dp0.." -B "%~dp0..\build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QTDIR%"
if errorlevel 1 exit /b 1

cmake --build "%~dp0..\build"
if errorlevel 1 exit /b 1

"%QTDIR%\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler "%~dp0..\build\VoiceChat.exe" >nul

echo.
echo [ok] build\VoiceChat.exe is ready