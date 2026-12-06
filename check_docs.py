"""Pack the payload, then check the wizard's document selection.

check_docs.cpp includes installer.cpp, so this exercises the same
ScanPayloadDocs/FindDoc code the wizard runs -- not a copy of the rule. It fails
when an app's nested LICENSE/README/CHANGES/NOTICES would beat the top-level
one, which is the regression that slipped through twice.

Usage:
    python check_docs.py             # packs first
    python check_docs.py --no-pack   # checks the payload.bin already on disk
"""

import os
import subprocess
import sys

BASE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(BASE, "_check_docs.exe")
LIBS = ["-lcomctl32", "-lshell32", "-lole32", "-loleaut32", "-luuid",
        "-ladvapi32", "-lcomdlg32", "-lshlwapi", "-lgdi32", "-luser32"]

PACK = "--no-pack" not in sys.argv
TOTAL = 3 if PACK else 2
step = 1

# Keep our step lines in order with the compiler and harness output.
sys.stdout.reconfigure(line_buffering=True)


def run(cmd):
    return subprocess.run(cmd, cwd=BASE).returncode


if PACK:
    print("[%d/%d] packing payload.bin (pack.py)" % (step, TOTAL))
    if run([sys.executable, "pack.py"]) != 0:
        sys.exit("pack.py failed; fix that before checking the documents")
    step += 1

print("[%d/%d] compiling check_docs.cpp" % (step, TOTAL))
try:
    rc = run(["g++", "-O2", "check_docs.cpp", "-o", EXE] + LIBS)
except FileNotFoundError:
    sys.exit("g++ not found: this check needs the same MinGW toolchain as the build")
if rc != 0:
    sys.exit("check_docs.cpp did not compile")
step += 1

print("[%d/%d] checking document selection" % (step, TOTAL))
try:
    rc = run([EXE])
finally:
    if os.path.exists(EXE):
        os.remove(EXE)

sys.exit(rc)
