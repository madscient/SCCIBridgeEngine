@echo off
REM ============================================================
REM generate_sln.bat
REM
REM   Generates a Visual Studio solution for IDE-based builds.
REM   Open the generated build64\ScciFmEngine.sln in Visual Studio
REM   and run "Build Solution" (ALL_BUILD). This will build the
REM   64-bit main components (ScciFmEngine.dll / sample_app.exe)
REM   and automatically sub-build the 32-bit bridge
REM   (scci_bridge32.exe), copying it into bin\<Config>\.
REM
REM   The 32-bit bridge sub-build is skipped automatically when
REM   its sources (scci_bridge32.cpp etc.) have not changed, so
REM   it only takes extra time on the first build or after edits.
REM
REM   If you prefer to build from the command line in two separate
REM   steps instead, do not use this script; see the "Method B"
REM   instructions in README.md.
REM
REM   NOTE: This file is saved as plain ASCII text on purpose, to
REM   avoid code page / character encoding issues on Japanese
REM   Windows (cmd.exe defaults to code page 932 / Shift_JIS).
REM ============================================================

setlocal

where cmake >nul 2>nul
if errorlevel 1 (
    echo [ERROR] cmake was not found.
    echo         Please install CMake and add it to your PATH.
    echo         https://cmake.org/download/
    pause
    exit /b 1
)

echo ============================================================
echo  ScciFmEngine: Generating Visual Studio solution
echo ============================================================
echo.
echo Generating build64\ScciFmEngine.sln ...
echo.

cmake -B build64 -G "Visual Studio 17 2022" -A x64 -DSCCIFM_BUILD_TARGET=main

if errorlevel 1 (
    echo.
    echo [ERROR] cmake configuration failed.
    echo         Please check that Visual Studio 2022 is installed.
    echo         If you are using a different Visual Studio version,
    echo         edit the generator name ("Visual Studio 17 2022")
    echo         in this script.
    pause
    exit /b 1
)

echo.
echo ============================================================
echo  Done:  build64\ScciFmEngine.sln
echo.
echo  Open this file in Visual Studio and run "Build Solution"
echo  (Ctrl+Shift+B / ALL_BUILD). This builds ScciFmEngine.dll
echo  and sample_app.exe (64-bit), plus scci_bridge32.exe
echo  (32-bit) automatically.
echo ============================================================
echo.

pause
endlocal
