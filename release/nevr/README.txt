EchoTablet 1.0.0 for nEVR
=========================

The arm tablet's extra pages (MUSIC, TOOLS: personal disc / goalie trainer, per-player VOLUME) and the
HAPTICS & VIEW settings page (haptic strength, FOV width and height, desktop eye), as one nEVR plugin.

Files
  plugins\EchoTablet.dll   the plugin (exports NvrPluginGetInfo / NvrPluginInit)
  plugins\EchoTablet.ini   per-player volume levels (EchoTablet writes it itself)
  personaldisc\*.dll       Personal Disc v3.0.1's two scripts, for <game>\bin\win10\scripts (the TOOLS page's
                           personal disc / goalie need them; install_nevr_local.bat puts them in)

config.yaml entry (install_nevr_local.bat writes it). It must be early, because the plugin mounts the
tablet's pages before the game reads its data:
  x-local-plugins: true
  plugins:
    - name: "EchoTablet"
      file: "EchoTablet.dll"
      enabled: true
      early: true

Needs the current PC echovr.exe; otherwise it turns itself off. On a server (NEVR_HOST_IS_SERVER / headless)
or Quest it does nothing. The DLL is unsigned, so it loads in an unsigned-allowed run (the default) and is
refused with -require-signed-plugins.

Credits
  Personal Disc v3.0.1 is nmdurkee's Personal Disc Everywhere (github.com/nmdurkee/EchoVR-Personal-Disc-Everywhere).
