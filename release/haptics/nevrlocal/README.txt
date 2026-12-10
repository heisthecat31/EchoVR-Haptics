EchoVR-Haptics 1.0.0 for nEVR (direct start or the Echo VR launcher)
=====================================================================

The haptics / view settings on their own, without the arm tablet:
  HAPTICS & VIEW (a page in Echo's own settings): haptic strength, FOV width and height, desktop eye (Left / Right)

This is the haptics part of EchoTablet. If you want the tablet too (MUSIC, TOOLS, personal disc, per-player
volume), use EchoTablet's nEVR pack instead: it has all of this built in. Only one of the two can be on.

Install
  1. Close Echo VR (and the launcher).
  2. Double-click install_nevr_local.bat.

It installs into every nEVR it finds:
  %LOCALAPPDATA%\nevr\echovr                       nEVR started directly
  %LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\   each Echo VR launcher version
In each one:
  plugins\             EchoVR-Haptics.dll
  config.yaml          turns local plugins on (x-local-plugins: true) and lists EchoVR-Haptics (early). Your other
                       plugins and settings stay; a backup (config.yaml.bak-<date>) is kept.
  launcher-mods.json   (launcher only) EchoVR-Haptics added as a mod from disk, turned on. A backup is kept.
An EchoTablet entry is taken out (turned off in the launcher): only one of the two can be on.
Run it again to update to a newer pack (put the new EchoVR-Haptics-nevr-<version>.zip next to it).

Uninstall
  install_nevr_local.bat -Uninstall   (from a command prompt in this folder)

Notes
  * The launcher must have started the game once (so its version folder exists), or nEVR must be installed directly.
  * Settings are saved in %LOCALAPPDATA%\rad\loneecho\echovr_haptics.json. FOV changes need a restart.
  * Log: <nevr folder>\plugins\EchoVR-Haptics.log.

Files
  install_nevr_local.bat / .ps1   the installer
  EchoVR-Haptics-nevr-1.0.0.zip   the pack
