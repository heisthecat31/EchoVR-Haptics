@echo off
rem EchoVR-Haptics for nEVR (direct start and the Echo VR launcher). Put EchoVR-Haptics-nevr-<version>.zip next to this
rem file and double-click it. "install_nevr_local.bat -Uninstall" removes it.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_nevr_local.ps1" -Plugin EchoVR-Haptics %*
pause
