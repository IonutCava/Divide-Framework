@echo off
rem Copyright (c) 2026 DIVIDE-Studio
setlocal EnableExtensions DisableDelayedExpansion
if not [%2]==[] goto invalid
set "configuration=Release"
set "buildPreset=windows-msvc-release-editor"
if [%1]==[] goto start
if /I "%~1"=="-R" goto start
if /I "%~1"=="Release" goto start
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
echo Usage: BUILD.bat [-R ^| Release ^| -D ^| Debug ^| -h ^| --help]
echo Build the editor and Project Manager without launching. Default: Release.
exit /b 0

:debug
set "configuration=Debug"
set "buildPreset=windows-msvc-debug-editor"

:start
pushd "%~dp0"
if errorlevel 1 exit /b 1
if /I "%VSCMD_ARG_TGT_ARCH%"=="x64" goto build
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" goto noCompiler
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
set "installation="
for /f "usebackq delims=" %%I in (`"%vswhere%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "installation=%%I"
if not defined installation goto noCompiler
call "%installation%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 goto noCompiler

:build
set "buildDir=Output\Build\windows-msvc-editor"
echo Building %configuration% editor and Project Manager (windows-msvc-editor)...
if not exist "%buildDir%\build-%configuration%.ninja" goto configure
findstr /B /R /C:"DIVIDE_STARTUP_TYPE:.*=IN_EDITOR$" "%buildDir%\CMakeCache.txt" >nul 2>&1
if not errorlevel 1 goto compile

:configure
cmake --preset windows-msvc-editor
if %errorlevel% neq 0 goto failed

:compile
cmake --build --preset %buildPreset% --target Divide-Project-Manager
if %errorlevel% neq 0 goto failed
set "output=%buildDir%\bin\%configuration%"
if not exist "%output%\Divide-Framework.exe" goto missing
if not exist "%output%\Divide-Project-Manager.exe" goto missing
echo Built %configuration% editor and Project Manager in "%output%".
popd
exit /b 0

:noCompiler
echo Error: install Visual Studio C++ build tools or run from an x64 developer prompt. 1>&2
popd
exit /b 1

:missing
echo Error: "%output%" lacks the Project Manager or editor executable. 1>&2
popd
exit /b 1

:failed
set "result=%errorlevel%"
echo Error: %configuration% build failed. Check the errors above and the prerequisites in README.md. 1>&2
popd
exit /b %result%
