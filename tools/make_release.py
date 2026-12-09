"""nevrlocal release zip from the built nevr DLL (run build_echotablet_nevr.bat first; set EXTRA=/DECHOCOMBAT_LOG
for a logging build).

    dist/EchoTablet-<v>-nevrlocal.zip  EchoTablet-nevrlocal/ install_nevr_local.bat/.ps1 + README.txt + EchoTablet-nevr-<v>.zip
    dist/nevrlocal/                    the same, unzipped
"""
import os, re, shutil, sys, zipfile

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
R = os.path.join(here, "release", "nevrlocal")
D = os.path.join(here, "dist")

readme = open(os.path.join(R, "README.txt"), encoding="utf-8").read()
v = re.match(r"EchoTablet (\S+)", readme).group(1)

dll = open(os.path.join(here, "out", "nevr", "EchoTablet.dll"), "rb").read()
if b"NvrPluginInit" not in dll:
    sys.exit("out/nevr/EchoTablet.dll must be the nevr build (build_echotablet_nevr.bat)")
ini = open(os.path.join(here, "config", "EchoTablet.ini"), "rb").read()


def zip_(path, entries):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries:
            z.writestr(name, data)


shutil.rmtree(os.path.join(D, "nevrlocal"), ignore_errors=True)
os.makedirs(os.path.join(D, "nevrlocal"))
pack = os.path.join(D, "nevrlocal", f"EchoTablet-nevr-{v}.zip")
zip_(pack, [("README.txt", readme.encode()), ("plugins/EchoTablet.dll", dll), ("plugins/EchoTablet.ini", ini)])
files = ["install_nevr_local.bat", "install_nevr_local.ps1", "README.txt"]
for f in files:
    shutil.copyfile(os.path.join(R, f), os.path.join(D, "nevrlocal", f))
out = os.path.join(D, f"EchoTablet-{v}-nevrlocal.zip")
zip_(out, [("EchoTablet-nevrlocal/" + f, open(os.path.join(D, "nevrlocal", f), "rb").read())
           for f in files + [os.path.basename(pack)]])
print("Built", out)
