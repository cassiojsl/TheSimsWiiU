@echo off
rem Vita build of the engine and viewer (VitaSDK in third_party\vitasdk, CMake/Ninja from tools\.venv).
setlocal
set ROOT=%~dp0..
set VITASDK=%ROOT%\third_party\vitasdk
set PATH=%VITASDK%\bin;%ROOT%\tools\.venv\Scripts;%PATH%
if not exist "%ROOT%\build\engine-vita\build.ninja" cmake -S "%~dp0." -B "%ROOT%\build\engine-vita" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="%VITASDK%\share\vita.toolchain.cmake" || exit /b 1
cmake --build "%ROOT%\build\engine-vita" || exit /b 1
