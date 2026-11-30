EchoTablet 1.0.0 (plugin loader build)
======================================

One DLL with the arm tablet's extra pages and the haptics / view settings:
  MUSIC      what is playing in Spotify, YouTube Music, Apple Music or any app in Windows' media controls:
             PREV / PLAY-PAUSE / NEXT, that app's volume, and a chip to switch between playing apps
  TOOLS      Personal Disc on/off and the Goalie trainer
  VOLUME     lobby list -> a player -> VOLUME: QUIETER / LOUDER for that player, 0-200 % (only what you hear)
  HAPTICS & VIEW (in Echo's own settings): haptic strength, FOV width and height, desktop eye (Left / Right)

Install
  1. Close Echo VR.
  2. Copy plugins\EchoTablet.dll and plugins\EchoTablet.ini into <Echo VR>\bin\win10\plugins\
     (the folder your plugin loader, dbgcore.dll, loads from). Keep your EchoTablet.ini on an update.
  3. If EchoVR-Haptics.dll is in that folder, delete it: its settings are built into EchoTablet.dll now.

Notes
  * Needs the current PC echovr.exe; on any other build it turns itself off.
  * Haptics / FOV / desktop eye are saved in %LOCALAPPDATA%\rad\loneecho\echovr_haptics.json.
    FOV changes need a restart.
  * MUSIC unpacks its helper (MusicWorker.exe) to %LOCALAPPDATA%\EchoTablet\music the first time the tab opens.
