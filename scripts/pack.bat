@echo off
REM Build + windeployqt + zip a portable Windows package: dist\VoiceChat-1.0-win64.zip
setlocal
cd /d "%~dp0.."
if not defined QTDIR set "QTDIR=C:\Qt\6.8.3\msvc2022_64"
set "QT=%QTDIR%"
for %%i in ("%~dp0..") do set "ROOT=%%~fi"
set "DIST=%ROOT%\dist\VoiceChat"
set "ZIP=%ROOT%\dist\VoiceChat-1.0-win64.zip"

call "%~dp0build.bat"
if errorlevel 1 goto :err

if exist "%ROOT%\dist" rmdir /s /q "%ROOT%\dist"
mkdir "%DIST%" || goto :err
copy /y "%ROOT%\build\VoiceChat.exe" "%DIST%" >nul

"%QT%\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --dir "%DIST%" "%DIST%\VoiceChat.exe"
if errorlevel 1 goto :err

if exist "%DIST%\dxcompiler.dll" del /q "%DIST%\dxcompiler.dll"

for %%f in (vcruntime140.dll vcruntime140_1.dll msvcp140.dll msvcp140_1.dll msvcp140_2.dll concrt140.dll) do (
  if exist "%WINDIR%\System32\%%f" copy /y "%WINDIR%\System32\%%f" "%DIST%" >nul
)

copy /y "%ROOT%\config.ini.example" "%DIST%\config.ini.example" >nul
copy /y "%ROOT%\config.ini.example" "%DIST%\config.ini" >nul
if exist "%ROOT%\docs\????.txt" copy /y "%ROOT%\docs\????.txt" "%DIST%\????.txt" >nul

powershell -NoProfile -Command "Compress-Archive -Path '%DIST%' -DestinationPath '%ZIP%' -CompressionLevel Optimal -Force"
if errorlevel 1 goto :err

echo [ok] %ZIP%
exit /b 0

:err
echo [fail] packaging stopped
exit /b 1