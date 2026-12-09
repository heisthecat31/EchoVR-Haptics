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

## Build

```
python -B tools\build_tablet.py        REM canvases + touch boxes -> assets\echotablet.pak, plugin\echotablet\tablet_tab.h
python -B tools\render_tablet.py       REM optional: build\tablet\renders\*.png, the tablet as Echo draws it
build_echotablet.bat                   REM MusicWorker.exe, then out\EchoTablet.dll (set EXTRA=/DECHOCOMBAT_LOG for a logging build)
```

`build_tablet.py` reads its canvas tools and the tools-tab base from `J:\EchoVR-Tools-Launcher\Doom-on-EchoVR`.
Stock resources it doesn't patch (the player page) come from the game at `ECHOVR_GAME` (default the Oculus
install). `plugin/music` is Doom-on-EchoVR's TabletMusic worker and client; `plugin/haptics` is EchoVR-Haptics'
`patches.cpp` / `desktop_eye.cpp`. `plugin/logdir.h` and `third_party/detours` are copies of the EchoBits&Bobs ones.

Logging build log (tablet side): `<game>\_local\echoCombatBetaLogs\EchoTablet.log`.

## nEVR build and release

```
build_echotablet_nevr.bat              REM out
evr\EchoTablet.dll: exports NvrPluginGetInfo / NvrPluginInit (set EXTRA=/DECHOCOMBAT_LOG for logs)
python -B tools\make_release.py        REM dist\EchoTablet-<v>-nevrlocal.zip: install_nevr_local.bat/.ps1 + README + the pack
```

The installer copies `EchoTablet.dll` (+ `.ini`) into every nEVR it finds (`%LOCALAPPDATA%
evr\echovr` and each
`%LOCALAPPDATA%\EchoVR_Launcher
evr\<version>`), lists it in `config.yaml` (`x-local-plugins: true`, `early: true`
outside the launcher) and, for the launcher, in `launcher-mods.json`. The nEVR build logs to
`<nevr folder>\_local\echoCombatBetaLogs\EchoTablet.log`. nEVR detours `CJson_GetFloat` itself; the settings hook
calls through that detour.
