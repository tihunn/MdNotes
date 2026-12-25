@echo off
rem Builds build\MdNotes.dll (x64). "build.bat test" also builds and runs the tests:
rem put Scintilla.dll and lexilla.dll (x64) into the build folder first.
setlocal
cd /d "%~dp0"
set "VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS echo Visual Studio C++ build tools not found & exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if not exist build mkdir build
cl /nologo /std:c++20 /utf-8 /O2 /MT /EHsc /W3 /LD /Iinclude /Isrc src\MdNotes.cpp /Fobuild\ /Febuild\MdNotes.dll || exit /b 1
if /i not "%1"=="test" exit /b 0
cl /nologo /std:c++17 /utf-8 /EHsc /Iinclude tests\host.cpp /Fobuild\ /Febuild\host.exe user32.lib gdi32.lib ole32.lib shell32.lib || exit /b 1
cd build
.\host.exe
