"""Release zips from the built DLLs. Build first, with EXTRA empty (no logs):
build_echotablet.bat, build_echotablet_nevr.bat and build_haptics.bat.

  python -I tools/make_release.py 1.0.2
    dist/EchoTablet-<v>.zip                 plugins/EchoTablet.dll (plugin loader build) + EchoTablet.ini + README.txt
    dist/EchoTablet-<v>-nevrlocal.zip       EchoTablet-nevrlocal/ install_nevr_local.bat/.ps1 + README.txt
                                            + EchoTablet-nevr-<v>.zip (plugin, ini, Personal Disc v3.0.1 scripts)
    dist/EchoVR-Haptics-<v>.zip             plugins/EchoVR-Haptics.dll (haptics only, plugin loader build) + README.txt
    dist/EchoVR-Haptics-<v>-nevrlocal.zip   EchoVR-Haptics-nevrlocal/ install_nevr_local.bat/.ps1 + README.txt
                                            + EchoVR-Haptics-nevr-<v>.zip
    dist/nevrlocal/, dist/haptics-nevrlocal/   the nevrlocal folders, unzipped
Templates: release/ (EchoTablet) and release/haptics/ (README version lines say 1.0.0 -> replaced with <v>).
The installer script (release/nevrlocal/install_nevr_local.ps1) is shared; the haptics .bat passes -Plugin.
Refuses a DLL built with logs.
"""
import hashlib, os, shutil, sys, zipfile

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
v = sys.argv[1] if len(sys.argv) > 1 else "1.0.2"
R, D = os.path.join(here, "release"), os.path.join(here, "dist")
INSTALLER = os.path.join(R, "nevrlocal", "install_nevr_local.ps1")


def text(path):
    return open(path, encoding="utf-8").read().replace("1.0.0", v)


def dll(path):
    b = open(path, "rb").read()
    if b"echoCombatBetaLogs" in b:
        sys.exit(f"{path} is a logging build: rebuild with EXTRA empty")
    return b


def zip_(out, items):
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in items:
            z.writestr(name, data)


def builds(name):
    """(plugin loader build, nevr build) of <name>.dll."""
    normal = dll(os.path.join(here, "out", f"{name}.dll"))
    nevr = dll(os.path.join(here, "build", "nevr", f"{name}.dll"))
    if b"NvrPluginInit" not in nevr or b"NvrPluginInit" in normal:
        sys.exit(f"build/nevr/{name}.dll must be the nevr build and out/{name}.dll the plugin loader one")
    return normal, nevr


def nevrlocal(name, templates, pack_items, folder):
    """dist/<name>-<v>-nevrlocal.zip: installer + README + the pack, and the same unzipped in dist/<folder>."""
    out = os.path.join(D, folder)
    os.makedirs(out)
    pack = os.path.join(out, f"{name}-nevr-{v}.zip")
    zip_(pack, pack_items)
    local = [("install_nevr_local.bat", text(os.path.join(templates, "install_nevr_local.bat")).encode()),
             ("install_nevr_local.ps1", open(INSTALLER, "rb").read()),
             ("README.txt", text(os.path.join(templates, "README.txt")).encode())]
    for f, data in local:
        open(os.path.join(out, f), "wb").write(data)
    zip_(os.path.join(D, f"{name}-{v}-nevrlocal.zip"),
         [(f"{name}-nevrlocal/" + f, data) for f, data in local] +
         [(f"{name}-nevrlocal/" + os.path.basename(pack), open(pack, "rb").read())])


tablet, tablet_nevr = builds("EchoTablet")
haptics, haptics_nevr = builds("EchoVR-Haptics")
if b"setup_bindings" in haptics + haptics_nevr:              # the tablet's script hook
    sys.exit("EchoVR-Haptics.dll has tablet code in it: build it with build_haptics.bat")
ini = open(os.path.join(here, "config", "EchoTablet.ini"), "rb").read()
# Personal Disc v3.0.1's two scripts (the tablet's personal disc / goalie need them), shipped in the EchoTablet nEVR
# pack and put into each nEVR game copy by the installer. Read from an install that has them (not kept in this repo).
PD = {"351c49438bd38225.dll": "5421de8a34703d9872df0fa3841443eee8a28577fb50461cc5c01e2911bcd911",
      "38965d90a823f03f.dll": "deca1e86cd437116a1afab07bcf228274d9d51274b385a92ab7568d346759c75"}
pd_dir = os.environ.get("PERSONAL_DISC_SCRIPTS", os.path.join("C:\\", "Oculus", "Games", "Software", "Software", "ready-at-dawn-echo-arena", "bin", "win10", "scripts"))
pd = {}
for name, sha in PD.items():
    path = os.path.join(pd_dir, name)
    if not os.path.isfile(path) or hashlib.sha256(open(path, "rb").read()).hexdigest() != sha:
        sys.exit(f"{path} is not Personal Disc v3.0.1 (set PERSONAL_DISC_SCRIPTS to a scripts folder that has it)")
    pd[name] = open(path, "rb").read()

shutil.rmtree(D, ignore_errors=True)
os.makedirs(D)
H = os.path.join(R, "haptics")
# EchoTablet: plugin loader, nevrlocal
zip_(os.path.join(D, f"EchoTablet-{v}.zip"), [
    ("README.txt", text(os.path.join(R, "normal", "README.txt"))),
    ("plugins/EchoTablet.dll", tablet), ("plugins/EchoTablet.ini", ini)])
nevrlocal("EchoTablet", os.path.join(R, "nevrlocal"),
          [("README.txt", text(os.path.join(R, "nevr", "README.txt"))),
           ("plugins/EchoTablet.dll", tablet_nevr), ("plugins/EchoTablet.ini", ini)] +
          [("personaldisc/" + n, b) for n, b in pd.items()], "nevrlocal")
# EchoVR-Haptics (haptics only): plugin loader, nevrlocal
zip_(os.path.join(D, f"EchoVR-Haptics-{v}.zip"), [
    ("README.txt", text(os.path.join(H, "normal", "README.txt"))),
    ("plugins/EchoVR-Haptics.dll", haptics)])
nevrlocal("EchoVR-Haptics", os.path.join(H, "nevrlocal"),
          [("README.txt", text(os.path.join(H, "nevr", "README.txt"))),
           ("plugins/EchoVR-Haptics.dll", haptics_nevr)], "haptics-nevrlocal")
for f in sorted(os.listdir(D)):
    p = os.path.join(D, f)
    if os.path.isfile(p):
        print(f, os.path.getsize(p))
