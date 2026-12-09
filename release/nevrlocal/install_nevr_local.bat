@echo off
rem EchoTablet for nEVR (direct start and the Echo VR launcher). Put EchoTablet-nevr-<version>.zip next to this file and
rem double-click it. "install_nevr_local.bat -Uninstall" removes it.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_nevr_local.ps1" %*
pause
