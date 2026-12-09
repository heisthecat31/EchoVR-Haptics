@echo off
rem EchoTablet.dll as a nevr-runtime plugin -> out\nevr\EchoTablet.dll (exports NvrPluginGetInfo / NvrPluginInit).
rem Plugin SDK header: ..\nevr-runtime\sdk\include. Install into %LOCALAPPDATA%\nevr\echovr\plugins (and/or
rem %LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\plugins) and list it in config.yaml with early: true.
rem set EXTRA=/DECHOCOMBAT_LOG for a logging build (log: <nevr folder>\_local\echoCombatBetaLogs\EchoTablet.log).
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
set "NEVRSDK=..\nevr-runtime\sdk\include"
if not exist out\nevr mkdir out\nevr
if not exist obj\echotablet_nevr mkdir obj\echotablet_nevr
if not exist obj\music mkdir obj\music
cl.exe /nologo /O2 /MT /EHsc /permissive- /std:c++20 /W3 /D_CRT_SECURE_NO_WARNINGS plugin\music\worker.cpp /Foobj\music\ /Fe"obj\music\MusicWorker.exe" /link windowsapp.lib ole32.lib
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
rc.exe /nologo /fo obj\echotablet_nevr\echotablet.res plugin\echotablet.rc
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
cl.exe /nologo /DECHOTABLET_NEVR %EXTRA% /LD /MT /O2 /EHa /W3 /std:c++17 /I%DETOURS% /Iplugin /I%NEVRSDK% /Foobj\echotablet_nevr\ /Fe"out\nevr\EchoTablet.dll" plugin\echotablet.cpp plugin\haptics\patches.cpp plugin\haptics\desktop_eye.cpp obj\echotablet_nevr\echotablet.res %DETOURS%\detours.lib
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
del /q out\nevr\*.exp out\nevr\*.lib 2>nul
echo Built out\nevr\EchoTablet.dll
