@echo off
setlocal
cd /d "%~dp0"

cmake -S . -B build -A x64
if errorlevel 1 goto :fail

cmake --build build --config Release --target CivVIReplay
if errorlevel 1 goto :fail

echo.
echo Build finished : %~dp0build\Release\CivVIReplay.exe
exit /b 0

:fail
echo.
echo Build failed, check the output above.
exit /b 1
