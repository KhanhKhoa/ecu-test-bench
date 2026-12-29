@echo off
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo Visual Studio with the "Desktop development with C++" workload is required. & exit /b 1)
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (echo C++ build tools not found. & exit /b 1)
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
rem A cache from another folder (project moved or renamed) must be discarded
set "HERE=%~dp0"
set "HERE=%HERE:~0,-1%"
set "HERE=%HERE:\=/%"
set "FRESH="
if exist build\CMakeCache.txt findstr /i /x /c:"CMAKE_HOME_DIRECTORY:INTERNAL=%HERE%" build\CMakeCache.txt >nul || set "FRESH=--fresh"
cmake %FRESH% -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl || exit /b 1
cmake --build build || exit /b 1
if "%1"=="test" ctest --test-dir build -j 8 --output-on-failure
