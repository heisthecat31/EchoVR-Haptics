@echo off
rem EchoVR-Haptics.dll: the haptics-only build (haptic strength, FOV, desktop eye and their HAPTICS & VIEW settings
rem page; no tablet). Builds both:
rem   out\EchoVR-Haptics.dll          plugin loader (bin\win10\plugins)
rem   build\nevr\EchoVR-Haptics.dll   nevr-runtime plugin (exports NvrPluginGetInfo / NvrPluginInit)
rem Plugin SDK header: set NEVRSDK to nevr-runtime's sdk\include (default ..\..\nevr-runtime\sdk\include).
rem Packaged by tools\make_release.py.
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
set "SRC=plugin\haptics\haptics_main.cpp plugin\haptics\patches.cpp plugin\haptics\desktop_eye.cpp %DETOURS%\detours.lib"
if not exist out mkdir out
if not exist obj\haptics mkdir obj\haptics
if not exist build\nevr\obj_haptics mkdir build\nevr\obj_haptics
cl.exe /nologo /DHAPTICS_ONLY /LD /MT /O2 /EHa /W3 /std:c++17 /I%DETOURS% /Iplugin\haptics /Foobj\haptics\ /Fe"out\EchoVR-Haptics.dll" %SRC%
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
cl.exe /nologo /DHAPTICS_ONLY /DHAPTICS_NEVR /LD /MT /O2 /EHa /W3 /std:c++17 /I%DETOURS% /Iplugin\haptics /I"%NEVRSDK%" /Fobuild\nevr\obj_haptics\ /Fe"build\nevr\EchoVR-Haptics.dll" %SRC%
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%
del /q out\EchoVR-Haptics.exp out\EchoVR-Haptics.lib build\nevr\EchoVR-Haptics.exp build\nevr\EchoVR-Haptics.lib 2>nul
echo Built out\EchoVR-Haptics.dll and build\nevr\EchoVR-Haptics.dll
