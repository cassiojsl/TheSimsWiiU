@echo off
rem PC build of the engine and its tools (Visual Studio 2022 + CMake/Ninja from tools\.venv).
setlocal
set ROOT=%~dp0..
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul || exit /b 1
set PATH=%ROOT%\tools\.venv\Scripts;%PATH%
if not exist "%ROOT%\build\engine-pc\build.ninja" cmake -S "%~dp0." -B "%ROOT%\build\engine-pc" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo || exit /b 1
cmake --build "%ROOT%\build\engine-pc" || exit /b 1
