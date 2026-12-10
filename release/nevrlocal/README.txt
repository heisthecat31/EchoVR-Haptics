EchoTablet 1.0.0 for nEVR (direct start or the Echo VR launcher)
=================================================================

For players on the latest nEVR build, whether they start Echo VR directly or from the Echo VR launcher.
One DLL with the arm tablet's MUSIC and TOOLS pages, per-player volume, and the HAPTICS & VIEW settings
(haptic strength, FOV width and height, which eye the desktop window shows).

Install
  1. Close Echo VR (and the launcher).
  2. Double-click install_nevr_local.bat.

It installs into every nEVR it finds:
  %LOCALAPPDATA%\nevr\echovr                       nEVR started directly
  %LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\   each Echo VR launcher version
In each one:
  plugins\             EchoTablet.dll, and EchoTablet.ini if you don't have it yet (your levels stay on an update)
  config.yaml          turns local plugins on (x-local-plugins: true) and lists EchoTablet (early). Your other
                       plugins and settings stay; a backup (config.yaml.bak-<date>) is kept.
  launcher-mods.json   (launcher only) EchoTablet added as a mod from disk, turned on: it shows on the launcher's
                       Mods page and the launcher lists it at every start. A backup is kept.
An EchoVR-Haptics entry is taken out (turned off in the launcher), because it is built into EchoTablet.dll.
Personal Disc v3.0.1 (the TOOLS page's personal disc and goalie need it) goes into the game copy each nEVR runs:
  <game>\bin\win10\scripts   351c49438bd38225.dll and 38965d90a823f03f.dll; the game's own are kept beside them
                              as <name>.echotablet-original, and -Uninstall puts them back.
  The game copies are found from nEVR's and the launcher's own records (e.g. C:\EchoVR\versions\<version>\...).
  If the launcher updates or repairs the game, run the installer again.
Run it again to update to a newer pack (put the new EchoTablet-nevr-<version>.zip next to it).

Use
  Arm tablet: the left tab is MUSIC (transport, app volume, source chip); TOOLS has Personal Disc and the
  Goalie trainer. Lobby list -> a player -> VOLUME: QUIETER / LOUDER for that player (0-200 %).
  Echo's settings -> HAPTICS & VIEW: haptic strength, FOV width / height (restart for FOV), desktop eye.

Uninstall
  install_nevr_local.bat -Uninstall   (from a command prompt in this folder)

Notes
  * The launcher must have started the game once (so its version folder exists), or nEVR must be installed directly.
  * If the launcher's Mods page says local plugins are off, run the installer again: it puts x-local-plugins: true back.
  * Needs the current PC echovr.exe; on any other build EchoTablet turns itself off. The server needs nothing.

Files
  install_nevr_local.bat / .ps1   the installer
  EchoTablet-nevr-1.0.0.zip       the pack

Credits
  Personal Disc v3.0.1 is nmdurkee's Personal Disc Everywhere (github.com/nmdurkee/EchoVR-Personal-Disc-Everywhere).
