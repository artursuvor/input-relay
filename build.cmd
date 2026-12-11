@echo off
setlocal
pushd "%~dp0" || exit /b 1
where cl.exe >nul 2>nul
if errorlevel 1 (
    echo Open an x64 Native Tools Command Prompt for Visual Studio and run build.cmd.
    exit /b 1
)
if not exist build mkdir build || exit /b 1
pushd build || exit /b 1
rc /nologo /fo app.res ..\src\app.rc || exit /b 1
cl /nologo /std:c++17 /utf-8 /EHsc /O1 /MT /W4 /WX /DUNICODE /D_UNICODE /DNOMINMAX ..\src\main.cpp ..\src\audio.cpp app.res /Fe:InputRelay.exe /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /INCREMENTAL:NO /MANIFEST:EMBED /MANIFESTINPUT:..\src\app.manifest user32.lib ole32.lib uuid.lib comctl32.lib
exit /b %errorlevel%
