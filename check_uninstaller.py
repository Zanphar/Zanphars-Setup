"""Check the uninstaller's manifest-driven file deletion.

check_uninstaller.cpp includes uninstaller.cpp, so this runs the real
RemoveInstalledFiles: a normal install, a planted user file, a planted file
inside an app folder, an escaping manifest, a missing manifest and a listed file
that is already gone. Every case works in its own folder under %TEMP%.

No payload is needed, so this does not run pack.py.

Usage: python check_uninstaller.py
"""

import os
import subprocess
import sys

BASE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(BASE, "_check_uninstaller.exe")
LIBS = ["-lcomctl32", "-lshell32", "-lole32", "-loleaut32", "-luuid",
        "-ladvapi32", "-lcomdlg32", "-lshlwapi", "-lgdi32", "-luser32"]

sys.stdout.reconfigure(line_buffering=True)


def run(cmd):
    return subprocess.run(cmd, cwd=BASE).returncode


print("[1/2] compiling check_uninstaller.cpp")
try:
    rc = run(["g++", "-O2", "check_uninstaller.cpp", "-o", EXE] + LIBS)
except FileNotFoundError:
    sys.exit("g++ not found: this check needs the same MinGW toolchain as the build")
if rc != 0:
    sys.exit("check_uninstaller.cpp did not compile")

print("[2/2] checking file removal")
try:
    rc = run([EXE])
finally:
    if os.path.exists(EXE):
        os.remove(EXE)

sys.exit(rc)
