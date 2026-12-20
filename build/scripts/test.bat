@echo off
rem Builds TaskTile and its unit tests, then runs the tests. Usage: test.bat [release|debug]
setlocal
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=release"
if /I "%CONFIG%"=="debug" (set "DIR=debug") else (set "DIR=release")

call "%~dp0build.bat" %DIR%
if errorlevel 1 exit /b 1

"%~dp0..\..\build\out\%DIR%\bin\TaskTileTests.exe"
exit /b %ERRORLEVEL%
