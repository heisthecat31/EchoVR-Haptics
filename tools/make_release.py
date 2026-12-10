"""Release zips from the built DLLs (run build_echotablet.bat with EXTRA empty, and build_echotablet_nevr.bat first).

  python -I tools/make_release.py 1.0.1
    dist/EchoTablet-<v>.zip            plugins/EchoTablet.dll (plugin loader build) + EchoTablet.ini + README.txt
    dist/EchoTablet-<v>-nevrlocal.zip  EchoTablet-nevrlocal/ install_nevr_local.bat/.ps1 + README.txt + EchoTablet-nevr-<v>.zip
    dist/nevrlocal/                    the same, unzipped
Templates: release/ (README version lines say 1.0.0 -> replaced with <v>). Refuses a DLL built with logs.
"""
import hashlib, os, shutil, sys, zipfile

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
v = sys.argv[1] if len(sys.argv) > 1 else "1.0.1"
R, D = os.path.join(here, "release"), os.path.join(here, "dist")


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


normal = dll(os.path.join(here, "out", "EchoTablet.dll"))
nevr = dll(os.path.join(here, "build", "nevr", "EchoTablet.dll"))
if b"NvrPluginInit" not in nevr or b"NvrPluginInit" in normal:
    sys.exit("build/nevr/EchoTablet.dll must be the nevr build and out/EchoTablet.dll the normal one")
ini = open(os.path.join(here, "config", "EchoTablet.ini"), "rb").read()
# Personal Disc v3.0.1's two scripts (the tablet's personal disc / goalie need them), shipped in the nEVR pack and
# put into each nEVR game copy by the installer. Read from an install that has them (not kept in this repo).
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
os.makedirs(os.path.join(D, "nevrlocal"))
zip_(os.path.join(D, f"EchoTablet-{v}.zip"), [
    ("README.txt", text(os.path.join(R, "normal", "README.txt"))),
    ("plugins/EchoTablet.dll", normal), ("plugins/EchoTablet.ini", ini)])
pack = os.path.join(D, "nevrlocal", f"EchoTablet-nevr-{v}.zip")
zip_(pack, [("README.txt", text(os.path.join(R, "nevr", "README.txt"))),
            ("plugins/EchoTablet.dll", nevr), ("plugins/EchoTablet.ini", ini)] +
     [("personaldisc/" + n, b) for n, b in pd.items()])
local = [(f, text(os.path.join(R, "nevrlocal", f)).encode() if f != "install_nevr_local.ps1"
          else open(os.path.join(R, "nevrlocal", f), "rb").read())
         for f in ("install_nevr_local.bat", "install_nevr_local.ps1", "README.txt")]
for f, data in local:
    open(os.path.join(D, "nevrlocal", f), "wb").write(data)
zip_(os.path.join(D, f"EchoTablet-{v}-nevrlocal.zip"),
     [("EchoTablet-nevrlocal/" + f, data) for f, data in local] +
     [("EchoTablet-nevrlocal/" + os.path.basename(pack), open(pack, "rb").read())])
for f in sorted(os.listdir(D)):
    p = os.path.join(D, f)
    if os.path.isfile(p):
        print(f, os.path.getsize(p))
