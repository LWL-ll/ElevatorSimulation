@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
if defined VCToolsInstallDir goto compile
set "VSINSTALL=%~1"
if not defined VSINSTALL for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"
if not defined VSINSTALL (
  echo Visual Studio C++ toolchain was not found.
  exit /b 1
)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
:compile
set "FLAGS=/nologo /std:c++17 /EHsc /O2 /MT /W4 /Iinclude"
cl %FLAGS% /c src\sim.cpp /Fobuild\sim.obj
if errorlevel 1 exit /b 1
cl %FLAGS% /c src\experiments.cpp /Fobuild\experiments.obj
if errorlevel 1 exit /b 1
cl %FLAGS% src\main.cpp build\sim.obj build\experiments.obj /Fobuild\main.obj /Febuild\elevator_sim.exe
if errorlevel 1 exit /b 1
cl %FLAGS% tests\tests.cpp build\sim.obj build\experiments.obj /Fobuild\tests.obj /Febuild\elevator_tests.exe
if errorlevel 1 exit /b 1
build\elevator_tests.exe
exit /b %ERRORLEVEL%
