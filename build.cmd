@echo off
rem Needs Visual Studio 2022 or newer (Desktop development with C++) and Rust. Pass "test" to build the test program too.
setlocal
cd /d "%~dp0"
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS echo Visual Studio C++ tools not found & exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build mkdir build
rem Library source paths end up inside the program. Keep them out of the user profile, whose folder is a person's name.
set "CARGO_HOME=%CD%\build\cargo-home"
pushd render
cargo build --release --locked --target x86_64-pc-windows-msvc --target-dir ..\build\cargo || exit /b 1
popd
set "LIBS=build\cargo\x86_64-pc-windows-msvc\release\dcd_render.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib bcrypt.lib advapi32.lib"
set "DLL=src\psd.cpp src\colour.cpp src\image.cpp src\documents.cpp src\launch.cpp"
set "OPT=/nologo /std:c++20 /O2 /EHsc /W4 /MT /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /wd4996"
rc /nologo /dDLL /fo build\dll.res src\version.rc || exit /b 1
rc /nologo /fo build\worker.res src\version.rc || exit /b 1
cl %OPT% /LD src\main.cpp %DLL% /Fobuild\ /Febuild\DcdThumbs.dll /link /DEF:src\DcdThumbs.def /guard:cf build\dll.res || exit /b 1
cl %OPT% src\worker.cpp /Fobuild\ /Febuild\DcdThumbsWorker.exe /link /SUBSYSTEM:WINDOWS /STACK:67108864 /guard:cf build\worker.res %LIBS% || exit /b 1
if "%1"=="test" cl %OPT% /Zi test.cpp %DLL% /Fobuild\ /Fdbuild\ /Febuild\test.exe || exit /b 1
