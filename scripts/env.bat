@echo off
REM Open a shell with Qt / CMake / Ninja / MSVC ready
if not defined QTDIR set "QTDIR=C:\Qt\6.8.3\msvc2022_64"
if not defined VCVARS64 set "VCVARS64=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set "PATH=%QTDIR%\bin;%PATH%"
call "%VCVARS64%" >nul
echo Qt    : %QTDIR%
echo CMake : & where cmake
echo Ninja : & where ninja
echo cl    : & where cl
cmd /k