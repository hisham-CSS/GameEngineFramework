@echo off
REM Configure + build Cat Splat Engine on Windows from any plain PowerShell or cmd window.
REM
REM Automatically loads the Visual Studio x64 compiler environment (preferring
REM Visual Studio 2022 to match existing preset build trees), builds the C# SDK
REM & Roslyn source generators if `dotnet` is installed, configures and builds
REM the requested CMake preset, and optionally runs CTest.
REM
REM Usage:
REM   scripts\win-build.cmd                                  (x64-relwithdebinfo)
REM   scripts\win-build.cmd x64-release
REM   scripts\win-build.cmd x64-debug
REM   scripts\win-build.cmd x64-relwithdebinfo-tests --test

setlocal enabledelayedexpansion

set "PRESET=%~1"
if "%PRESET%"=="" set "PRESET=x64-relwithdebinfo"

set "RUN_TESTS=0"
if /I "%~2"=="--test" set "RUN_TESTS=1"
if /I "%~1"=="--test" (
    set "PRESET=x64-relwithdebinfo-tests"
    set "RUN_TESTS=1"
)

if "%CSE_VCPKG_ROOT%"=="" (
    if not "%VCPKG_ROOT%"=="" (
        set "CSE_VCPKG_ROOT=%VCPKG_ROOT%"
    ) else (
        echo ERROR: CSE_VCPKG_ROOT is not set.
        echo   Set it once to your vcpkg checkout and restart your terminal:
        echo     setx CSE_VCPKG_ROOT C:\path\to\vcpkg
        exit /b 1
    )
)

if not exist "%CSE_VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" (
    echo ERROR: vcpkg toolchain not found at:
    echo   %CSE_VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake
    exit /b 1
)

REM Prefer Visual Studio 2022 x64 environment when installed (avoids STL version
REM mismatches if a newer VS preview/2026 is installed side-by-side).
set "VCVARS="
for %%E in (Enterprise Professional Community BuildTools) do (
    if not defined VCVARS (
        if exist "C:\Program Files\Microsoft Visual Studio\2022\%%E\VC\Auxiliary\Build\vcvars64.bat" (
            set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\%%E\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
)

if defined VCVARS (
    call "%VCVARS%" >nul || exit /b 1
) else (
    call "%~dp0ci\msvc_env.cmd" || exit /b 1
)

set "ROOT=%~dp0.."
pushd "%ROOT%"

where dotnet >nul 2>&1
if %ERRORLEVEL%==0 (
    echo [1/3] Building C# SDK and Roslyn generators (Release^)...
    dotnet build Scripting\CatSplat.SDK\CatSplat.SDK.csproj -c Release -v quiet || goto :fail
    dotnet build Scripting\CatSplat.Generators\CatSplat.Generators.csproj -c Release -v quiet || goto :fail
) else (
    echo [1/3] dotnet SDK not found on PATH -- skipping C# SDK build.
)

echo [2/3] Configuring CMake preset "%PRESET%"...
cmake --preset "%PRESET%" || goto :fail

echo [3/3] Building CMake preset "%PRESET%"...
cmake --build --preset "%PRESET%" || goto :fail

if "%RUN_TESTS%"=="1" (
    echo Running CTest for preset "%PRESET%"...
    ctest --preset "%PRESET%" --output-on-failure -j 4 || goto :fail
)

set "CFG=RelWithDebInfo"
if /I "%PRESET%"=="x64-debug"   set "CFG=Debug"
if /I "%PRESET%"=="x64-release" set "CFG=Release"

echo.
echo Build succeeded (%PRESET%^). Launch from:
echo   Hub:    out\build\%PRESET%\build\bin\%CFG%\Launcher.exe
echo   Editor: out\build\%PRESET%\build\bin\%CFG%\Editor.exe --vulkan
echo   Player: out\build\%PRESET%\build\bin\%CFG%\Player.exe
popd
exit /b 0

:fail
popd
exit /b 1
