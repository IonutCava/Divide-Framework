@echo off
setlocal
if not [%2]==[] goto invalid
set "configuration=Release"
if [%1]==[] goto locate
if /I "%~1"=="-R" goto locate
if /I "%~1"=="Release" goto locate
if /I "%~1"=="-D" goto debug
if /I "%~1"=="Debug" goto debug
if /I "%~1"=="-h" goto help
if /I "%~1"=="--help" goto help
if "%~1"=="/?" goto help

:invalid
call :usage 1>&2
exit /b 2

:help
call :usage
exit /b 0

:usage
echo Usage: RUN.bat [-R ^| Release ^| -D ^| Debug ^| -h ^| --help]
echo Prefer Release, falling back to Debug. Use -D to require Debug.
exit /b 0

:debug
set "configuration=Debug"

:locate
pushd "%~dp0"
if errorlevel 1 exit /b 1
set "binaryRoot=Output\Build\windows-msvc-editor\bin"
call :ready %configuration%
if not errorlevel 1 goto launch
if "%configuration%"=="Debug" goto build
call :ready Debug
if errorlevel 1 goto build
echo No complete Release build found. Using Debug.
set "configuration=Debug"
goto launch

:ready
if not exist "%binaryRoot%\%1\Divide-Project-Manager.exe" exit /b 1
if not exist "%binaryRoot%\%1\Divide-Framework.exe" exit /b 1
exit /b 0

:build
call ".\BUILD.bat" %configuration%
if %errorlevel% neq 0 goto finish

:launch
echo Launching %configuration% Project Manager (windows-msvc-editor)...
"%binaryRoot%\%configuration%\Divide-Project-Manager.exe"
:finish
set "result=%errorlevel%"
popd
exit /b %result%
