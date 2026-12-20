@echo off
rem TaskTile build entry point. Usage: build.bat [release|debug]
rem   TT_VS_DIR  Visual Studio installation to use (default: found by vswhere)
rem   TT_TOOLS   folder that holds cmake.exe and ninja.exe (default: PATH)
setlocal
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=release"
set "ROOT=%~dp0..\.."

if not defined TT_VS_DIR if exist "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "TT_VS_DIR=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"
if not defined TT_VS_DIR if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "TT_VS_DIR=%%i"
if not exist "%TT_VS_DIR%\VC\Auxiliary\Build\vcvars64.bat" goto :no_vs

if defined TT_TOOLS set "PATH=%TT_TOOLS%;%PATH%"

call "%TT_VS_DIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :no_vcvars

where cmake.exe >nul 2>nul
if errorlevel 1 goto :no_cmake
where ninja.exe >nul 2>nul
if errorlevel 1 goto :no_ninja

cd /d "%ROOT%"
if /I "%CONFIG%"=="debug" (
  set "BUILD_TYPE=Debug"
  set "BUILD_DIR=build\out\debug"
) else (
  set "BUILD_TYPE=Release"
  set "BUILD_DIR=build\out\release"
)

echo [build] toolchain: %TT_VS_DIR%
echo [build] configuring %BUILD_TYPE% into %BUILD_DIR%
cmake -S . -B "%BUILD_DIR%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=%BUILD_TYPE% ^
  -DCMAKE_CXX_COMPILER=cl -DCMAKE_MT=mt
if errorlevel 1 exit /b 1

echo [build] compiling
cmake --build "%BUILD_DIR%" --parallel
if errorlevel 1 exit /b 1

echo [build] OK: %BUILD_DIR%\bin\TaskTile.exe
exit /b 0

:no_vs
echo [build] ERROR: Visual Studio with the C++ toolset was not found.
echo [build]        Set TT_VS_DIR to the installation folder that contains VC\Auxiliary\Build\vcvars64.bat
exit /b 1
:no_vcvars
echo [build] ERROR: vcvars64.bat failed
exit /b 1
:no_cmake
echo [build] ERROR: cmake.exe not found on PATH (set TT_TOOLS or install CMake 3.25+)
exit /b 1
:no_ninja
echo [build] ERROR: ninja.exe not found on PATH (set TT_TOOLS or install Ninja)
exit /b 1
