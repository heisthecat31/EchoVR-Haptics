@echo off
rem EchoTablet.dll as a nevr-runtime plugin -> build\nevr\EchoTablet.dll (release: no logs).
rem Plugin SDK header: set NEVRSDK to nevr-runtime's sdk\include (default ..\..\nevr-runtime\sdk\include).
rem Run python -B tools\build_tablet.py first when the tablet pages change. Packaged by tools\make_release.py.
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
if not defined NEVRSDK set "NEVRSDK=..\..\nevr-runtime\sdk\include"
if not exist "%NEVRSDK%\nevr\plugin_interface.h" (
    echo [ERROR] nevr plugin SDK not found at %NEVRSDK% ^(set NEVRSDK to nevr-runtime's sdk\include^).
    exit /b 1
)
if not exist build\nevr\obj mkdir build\nevr\obj
if not exist obj\music mkdir obj\music
cl.exe /nologo /O2 /MT /EHsc /permissive- /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS plugin\music\worker.cpp /Foobj\music\ /Fe"obj\music\MusicWorker.exe" /link windowsapp.lib ole32.lib
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
rc.exe /nologo /fo build\nevr\obj\echotablet.res plugin\echotablet.rc
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
cl.exe /nologo /DECHOTABLET_NEVR %EXTRA% /LD /MT /O2 /EHa /W3 /std:c++17 /I%DETOURS% /Iplugin /I"%NEVRSDK%" /Fobuild\nevr\obj\ /Fe"build\nevr\EchoTablet.dll" plugin\echotablet.cpp plugin\haptics\patches.cpp plugin\haptics\desktop_eye.cpp build\nevr\obj\echotablet.res %DETOURS%\detours.lib
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
del /q build\nevr\*.exp build\nevr\*.lib 2>nul
echo Built build\nevr\EchoTablet.dll
