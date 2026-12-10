EchoVR-Haptics 1.0.0 for nEVR
=============================

The haptics / view settings on their own (haptic strength, FOV width and height, desktop eye, on a HAPTICS & VIEW
page in Echo's settings), without the arm tablet, as one nEVR plugin. EchoTablet has all of this built in:
install one or the other.

Files
  plugins\EchoVR-Haptics.dll   the plugin (exports NvrPluginGetInfo / NvrPluginInit)

config.yaml entry (install_nevr_local.bat writes it):
  x-local-plugins: true
  plugins:
    - name: "EchoVR-Haptics"
      file: "EchoVR-Haptics.dll"
      enabled: true
      early: true

On a server (NEVR_HOST_IS_SERVER / headless) or Quest it does nothing. The DLL is unsigned, so it loads in an
unsigned-allowed run (the default) and is refused with -require-signed-plugins.
