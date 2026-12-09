EchoTablet 1.0.0 for nEVR (direct start or the Echo VR launcher) - logging build
=================================================================================

The arm tablet's extra pages for players on the latest nEVR build:
  MUSIC   what's playing in Spotify / YouTube Music / any Windows media app: prev, play/pause, next, volume
  TOOLS   Personal Disc on/off and the Goalie trainer (needs Personal Disc v3.0.1's scripts)
  VOLUME  lobby list -> a player -> VOLUME: 0-200 % for that player's voice (only what you hear)
  plus HAPTICS & VIEW in Echo's settings: haptic strength, FOV, which eye the desktop window shows.

Install
  1. Close Echo VR (and the launcher).
  2. Double-click install_nevr_local.bat.

It installs into every nEVR it finds:
  %LOCALAPPDATA%\nevr\echovr                       nEVR started directly
  %LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\   each Echo VR launcher version
In each one:
  plugins\             EchoTablet.dll, and EchoTablet.ini if you don't have it yet (your volumes stay on an update)
  config.yaml          turns local plugins on (x-local-plugins: true) and lists EchoTablet (early: true).
                       Your other plugins and settings stay; a backup (config.yaml.bak-<date>) is kept.
  launcher-mods.json   (launcher only) EchoTablet added as a mod from disk, turned on. A backup is kept.

Logs (this is a logging build)
  <nevr folder>\_local\echoCombatBetaLogs\EchoTablet.log     the tablet, music, volume and package side
  <nevr folder>\plugins\EchoTablet-Haptics.log               haptics / FOV / desktop eye
  e.g. %LOCALAPPDATA%\nevr\echovr\_local\echoCombatBetaLogs\EchoTablet.log
  nEVR's own log also says whether it loaded EchoTablet ([NEVR.PLUGIN] lines).
  "not the echovr.exe build we know: off" in the log means this echovr.exe isn't the one EchoTablet supports.

Uninstall
  install_nevr_local.bat -Uninstall   (from a command prompt in this folder)

Notes
  * The launcher must have started the game once (so its version folder exists), or nEVR must be installed directly.
  * Needs the current PC echovr.exe; on any other build EchoTablet turns itself off. The server needs nothing.
  * Don't install EchoVR-Haptics.dll or EchoTabletTrainer.dll alongside it.

Files
  install_nevr_local.bat / .ps1   the installer
  EchoTablet-nevr-1.0.0.zip       the pack: plugins\EchoTablet.dll + EchoTablet.ini
