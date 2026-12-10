EchoVR-Haptics 1.0.0 (plugin loader build)
==========================================

The haptics / view settings on their own, without the arm tablet:
  HAPTICS & VIEW (a page in Echo's own settings): haptic strength, FOV width and height, desktop eye (Left / Right)

This is the haptics part of EchoTablet. If you want the tablet too (MUSIC, TOOLS, per-player volume), use
EchoTablet instead: it has all of this built in. Install one or the other, not both.

Install
  1. Close Echo VR.
  2. Copy plugins\EchoVR-Haptics.dll into <Echo VR>\bin\win10\plugins\
     (the folder your plugin loader, dbgcore.dll, loads from).
  3. If EchoTablet.dll is in that folder, delete it (or keep it and delete EchoVR-Haptics.dll instead).

Notes
  * Settings are saved in %LOCALAPPDATA%\rad\loneecho\echovr_haptics.json. FOV changes need a restart.
  * Log: plugins\EchoVR-Haptics.log.
