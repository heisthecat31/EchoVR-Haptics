@echo off
rem EchoTablet.dll -> out\EchoTablet.dll: the arm tablet (MUSIC / TOOLS: personal disc, goalie / per-player volume)
rem plus haptics, FOV and desktop eye. MusicWorker.exe is built first and embedded (RCDATA 302).
rem Run python -B tools\build_tablet.py first when the tablet pages change. set EXTRA=/DECHOCOMBAT_LOG for a logging build.
setlocal
set "VARS_BAT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VARS_BAT=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
)
if not defined VARS_BAT (
    echo [ERROR] MSVC not found.
    exit /b 1
)
if not defined VSCMD_ARG_TGT_ARCH call "%VARS_BAT%" >nul
cd /d "%~dp0"
set "DETOURS=third_party\detours"
if not exist out mkdir out
if not exist obj\echotablet mkdir obj\echotablet
if not exist obj\music mkdir obj\music
cl.exe /nologo /O2 /MT /EHsc /permissive- /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS plugin\music\worker.cpp /Foobj\music\ /Fe"obj\music\MusicWorker.exe" /link windowsapp.lib ole32.lib
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
rc.exe /nologo /fo obj\echotablet\echotablet.res plugin\echotablet.rc
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
cl.exe /nologo %EXTRA% /LD /MT /O2 /EHa /W3 /std:c++17 /I%DETOURS% /Iplugin /Foobj\echotablet\ /Fe"out\EchoTablet.dll" plugin\echotablet.cpp plugin\haptics\patches.cpp plugin\haptics\desktop_eye.cpp obj\echotablet\echotablet.res %DETOURS%\detours.lib
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
del /q out\*.exp out\*.lib 2>nul
echo Built out\EchoTablet.dll
