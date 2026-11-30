# EchoTablet

`EchoTablet.dll`: one plugin for `bin\win10\plugins` with the arm tablet's extra pages and the haptics / view
settings.

- **MUSIC** (the left tablet tab): what is playing in Spotify, YouTube Music, Apple Music or any app that shows
  in Windows' media controls, with PREV / PLAY-PAUSE / NEXT, that app's volume, and a chip to switch between
  playing apps. The media work runs in `MusicWorker.exe`, which is built into the DLL and unpacked to
  `%LOCALAPPDATA%\EchoTablet\music` the first time the tab opens.
- **TOOLS**: Personal Disc on/off and the Goalie trainer (needs Personal Disc v3.0.1's scripts).
- **Per-player volume**: lobby list → a player → **VOLUME**. The player page's option grid becomes
  QUIETER / LOUDER for that player: 0–200 % in 10 % steps (0 % is silent). It changes only what you hear.
  Levels are kept per player name in `EchoTablet.ini` `[volume]` beside the DLL (template:
  `config/EchoTablet.ini`). Above 100 % the game's own voice limiter still caps loud speech.
- **Haptics, FOV and Desktop Eye** (from EchoVR-Haptics): the **HAPTICS & VIEW** page in Echo's own settings:
  haptic strength, FOV width and height (restart for FOV), and which eye the desktop window shows (Left or
  Right). Saved in `%LOCALAPPDATA%\rad\loneecho\echovr_haptics.json`; log in `plugins\EchoTablet-Haptics.log`.
  Don't install `EchoVR-Haptics.dll` alongside this.

## Install

Releases (`tools\make_release.py`) come in two forms:

- **`EchoTablet-<v>.zip`**: for a plugin loader (`dbgcore.dll`) that loads `<Echo VR>in\win10\plugins`. Copy
  `plugins\EchoTablet.dll` and `EchoTablet.ini` there, and delete `EchoVR-Haptics.dll` if it is there.
- **`EchoTablet-<v>-nevrlocal.zip`**: for nEVR, started directly or from the Echo VR launcher. Unzip and double-click
  `install_nevr_local.bat`. It puts `EchoTablet.dll` into `%LOCALAPPDATA%
evr\echovr\plugins` and each
  `%LOCALAPPDATA%\EchoVR_Launcher
evr\<version>\plugins`, turns local plugins on in `config.yaml`, lists
  EchoTablet (`early: true`), adds it to the launcher's `launcher-mods.json`, and takes out an `EchoVR-Haptics`
  entry. Backups of both files are kept. `install_nevr_local.bat -Uninstall` removes it.

## Build

```
python -B toolsuild_tablet.py        REM canvases + touch boxes -> assets\echotablet.pak, plugin\echotablet	ablet_tab.h
python -B toolsender_tablet.py       REM optional: build	abletenders\*.png, the tablet as Echo draws it
build_echotablet.bat                   REM MusicWorker.exe, then out\EchoTablet.dll (set EXTRA=/DECHOCOMBAT_LOG for a logging build)
build_echotablet_nevr.bat              REM nEVR plugin -> build
evr\EchoTablet.dll (needs nevr-runtime's SDK, see below)
python -I tools\make_release.py 1.0.0  REM dist\EchoTablet-1.0.0.zip and dist\EchoTablet-1.0.0-nevrlocal.zip
```

The nEVR build compiles with `/DECHOTABLET_NEVR`: the DLL exports `NvrPluginGetInfo`, `NvrPluginGetApiVersion`,
`NvrPluginGetCapabilities` and `NvrPluginInit`, and starts from `NvrPluginInit` instead of `DllMain` (nothing on a
server, headless host or Quest). It includes `<nevr/plugin_interface.h>` from nevr-runtime's `sdk\include`, which is
not copied here: set `NEVRSDK` to that folder (default `..\..
evr-runtime\sdk\include`).

`build_tablet.py` reads its canvas tools and the tools-tab base from `J:\EchoVR-Tools-Launcher\Doom-on-EchoVR`.
Stock resources it doesn't patch (the player page) come from the game at `ECHOVR_GAME` (default the Oculus
install). `assets\echotablet.pak` and `plugin\echotablet	ablet_tab.h` are its output and are committed, so the
DLLs build without it. `plugin/music` is Doom-on-EchoVR's TabletMusic worker and client; `plugin/haptics` is the
haptics, FOV and desktop-eye code (formerly EchoVR-Haptics.dll).

Logging build log (tablet side): `<game>\_local\echoCombatBetaLogs\EchoTablet.log`.
