@echo off
setlocal
set "configuration=Release"
set "buildPreset=windows-msvc-release-editor"
if "%~1"=="" goto locate
if /I "%~1"=="-R" goto locate
if /I "%~1"=="Release" goto locate
if /I "%~1"=="-D" goto debug
if /I "%~1"=="Debug" goto debug
echo Usage: RUN.bat [-R ^| Release ^| -D ^| Debug]
exit /b 2

:debug
set "configuration=Debug"
set "buildPreset=windows-msvc-debug-editor"

:locate
pushd "%~dp0"
if errorlevel 1 exit /b 1
set "binaryRoot=Output\Build\windows-msvc-editor\bin"
if exist "%binaryRoot%\%configuration%\Divide-Project-Manager.exe" goto launch
if /I "%configuration%"=="Debug" goto build
if not exist "%binaryRoot%\Debug\Divide-Project-Manager.exe" goto build
echo No Release manager found. Using Debug.
set "configuration=Debug"
goto launch

:build
echo No manager executable found. Configuring and building %configuration%...
cmake --preset windows-msvc-editor
if errorlevel 1 goto failed
cmake --build --preset %buildPreset% --target Divide-Project-Manager
if errorlevel 1 goto failed
if not exist "%binaryRoot%\%configuration%\Divide-Project-Manager.exe" (
    echo Error: build completed but the Project Manager executable is missing.
    popd
    exit /b 1
)

:launch
echo Launching %configuration% Project Manager...
"%binaryRoot%\%configuration%\Divide-Project-Manager.exe"
set "result=%errorlevel%"
popd
exit /b %result%

:failed
set "result=%errorlevel%"
echo Error: could not build the Project Manager. Run from a developer command prompt with CMake and Ninja on PATH.
popd
exit /b %result%
