# EchoTablet

One Echo VR (PC) mod, `EchoTablet.dll`, that adds extra pages to the arm tablet and a haptics / view settings
page. If you only want the haptics / view settings, there is a haptics-only build, `EchoVR-Haptics.dll` (no
tablet). Install one or the other, not both.

## Features

- **MUSIC** (the tablet's left tab): what is playing in Spotify, YouTube Music, Apple Music or any app that shows
  in Windows' media controls. PREV / PLAY-PAUSE / NEXT, that app's volume, and a chip to switch between playing
  apps. The media work runs in a small helper, `MusicWorker.exe`, which is built into the DLL and unpacked to
  `%LOCALAPPDATA%\EchoTablet\music` the first time the tab opens.
- **TOOLS**: Personal Disc on/off and the Goalie trainer. These need [Personal Disc Everywhere](https://github.com/nmdurkee/EchoVR-Personal-Disc-Everywhere) v3.0.1
  by nmdurkee; the nEVR installer puts it in for you.
- **Per-player volume**: lobby list → a player → **VOLUME**. QUIETER / LOUDER for that player, 0–200 % in 10 %
  steps (0 % is silent). It only changes what you hear. Levels are saved per player name in `EchoTablet.ini`
  next to the DLL. Above 100 %, the game's own voice limiter still caps loud speech.
- **HAPTICS & VIEW** (in Echo's own settings menu):
  - haptic strength
  - FOV width and height (takes effect after a restart)
  - desktop eye: whether the desktop window shows the Left or Right eye

  Saved in `%LOCALAPPDATA%\rad\loneecho\echovr_haptics.json`.

Needs the current PC `echovr.exe`. On any other build the mod turns itself off. On a server, a headless host or
Quest it does nothing.

## Install

Download a release zip. There are four:

| Zip | What |
| --- | --- |
| `EchoTablet-<version>-nevrlocal.zip` | everything (tablet + haptics), for nEVR |
| `EchoTablet-<version>.zip` | everything (tablet + haptics), for a plugin loader |
| `EchoVR-Haptics-<version>-nevrlocal.zip` | haptics / FOV / desktop eye only, for nEVR |
| `EchoVR-Haptics-<version>.zip` | haptics / FOV / desktop eye only, for a plugin loader |

The haptics-only zips install the same way as the EchoTablet ones below (`EchoVR-Haptics.dll` instead of
`EchoTablet.dll`, no `.ini`, no Personal Disc). Each nEVR installer turns the other plugin off.

### nEVR (direct start or the Echo VR launcher): `EchoTablet-<version>-nevrlocal.zip`

1. Close Echo VR and the launcher.
2. Unzip, then double-click `install_nevr_local.bat`.

The installer finds every nEVR install:

- `%LOCALAPPDATA%\nevr\echovr` (nEVR started directly)
- `%LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\` (each launcher version)

In each one it:

- copies `EchoTablet.dll` into `plugins\`, plus `EchoTablet.ini` if you don't have one yet (your levels are kept);
- turns local plugins on in `config.yaml` and lists EchoTablet with `early: true`, keeping your other plugins;
- adds EchoTablet to the launcher's `launcher-mods.json`, so it shows on the Mods page;
- turns off an old `EchoVR-Haptics` entry.

It also puts [Personal Disc Everywhere](https://github.com/nmdurkee/EchoVR-Personal-Disc-Everywhere) v3.0.1's two scripts into each game copy nEVR runs
(`<game>\bin\win10\scripts`, e.g. under `C:\EchoVR\versions\<version>`), keeping the game's own as
`<name>.echotablet-original`. If the launcher repairs or updates the game, run the installer again.

It backs up `config.yaml` and `launcher-mods.json` first. To remove the mod, run `install_nevr_local.bat -Uninstall`
from a command prompt in that folder.

### Plugin loader: `EchoTablet-<version>.zip`

For a plugin loader (`dbgcore.dll`) that loads `<Echo VR>\bin\win10\plugins`:

1. Close Echo VR.
2. Copy `plugins\EchoTablet.dll` and `plugins\EchoTablet.ini` into `<Echo VR>\bin\win10\plugins\`.
3. Delete `EchoVR-Haptics.dll` from that folder if it's there.

## Build

Needs Visual Studio's C++ tools (x64) and Python 3.

```
build_echotablet.bat                    REM plugin-loader build -> out\EchoTablet.dll
build_echotablet_nevr.bat               REM nEVR build -> build\nevr\EchoTablet.dll
build_haptics.bat                       REM haptics only -> out\EchoVR-Haptics.dll, build\nevr\EchoVR-Haptics.dll
python -I tools\make_release.py 1.0.2   REM the four release zips -> dist\
```

Both builds compile `MusicWorker.exe` first and embed it in the DLL. Set `EXTRA=/DECHOCOMBAT_LOG` before
`build_echotablet.bat` for a logging build; `make_release.py` refuses logging builds.

The nEVR build needs nevr-runtime's plugin SDK, which isn't copied into this repo. Set `NEVRSDK` to its
`sdk\include` folder (default `..\..\nevr-runtime\sdk\include`). That build defines `ECHOTABLET_NEVR`: the DLL
exports `NvrPluginGetInfo`, `NvrPluginGetApiVersion`, `NvrPluginGetCapabilities` and `NvrPluginInit`, and starts
from `NvrPluginInit` instead of `DllMain`.

`build_haptics.bat` builds `plugin\haptics\haptics_main.cpp` with the haptics code only (`HAPTICS_ONLY`, and
`HAPTICS_NEVR` for the nEVR one): haptic strength, FOV, desktop eye and their settings page, no tablet. If both
DLLs end up loaded, the second one leaves the haptics to the first.

### Tablet pages

The tablet pages are already built: `assets\echotablet.pak` and `plugin\echotablet\tablet_tab.h` are committed.
Rebuild them only when you change a page:

```
python -B tools\build_tablet.py         REM -> assets\echotablet.pak, plugin\echotablet\tablet_tab.h
python -B tools\render_tablet.py        REM optional previews -> build\tablet\renders\*.png
```

`build_tablet.py` uses the canvas tools from a Doom-on-EchoVR checkout and helpers from an EchoVR-Map-Editor
checkout. By default it looks two folders up from this repo; set `DOOM_ON_ECHOVR` / `ECHOVR_MAP_EDITOR` to point
elsewhere. It reads stock resources from the game folder in `ECHOVR_GAME` (default: the Oculus install).

## Layout

| Path | What it is |
| --- | --- |
| `plugin/echotablet.cpp` | the tablet pages, per-player volume and the plugin entry points |
| `plugin/echotablet/` | tablet bindings and the generated page table |
| `plugin/haptics/` | haptics, FOV and desktop eye |
| `plugin/music/` | the MUSIC tab's client and `MusicWorker.exe` |
| `third_party/detours/` | Microsoft Detours (MIT) |
| `release/` | release README templates and the nEVR installer |
| `tools/` | tablet page builder, previews, release packager |

## Logs

- Haptics: `EchoTablet-Haptics.log` next to the DLL.
- Logging builds only: `<game>\_local\echoCombatBetaLogs\EchoTablet.log`.

## Credits

- Personal disc: [EchoVR Personal Disc Everywhere](https://github.com/nmdurkee/EchoVR-Personal-Disc-Everywhere) by nmdurkee. EchoTablet's TOOLS page
  (Personal Disc on/off, Goalie trainer) is built on its v3.0.1 scripts, which the nEVR release ships and installs.
