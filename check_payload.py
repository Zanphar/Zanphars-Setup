"""Pack the payload, then check it against its expected content and unpack it.

Three things are checked:
  * payload.bin still contains the files listed in payload_expected.txt, with the
    same sizes -- so a payload that silently loses files (or gains them) fails,
    which the unpack check alone cannot see;
  * every entry unpacks byte-identically to payload_stage;
  * a damaged entry is rejected instead of being written.

check_payload.cpp includes installer.cpp, so the unpacking is the installer's
own ParsePayload/ReadEntry.

Usage:
    python check_payload.py            # packs first
    python check_payload.py --no-pack  # checks the payload.bin already on disk
    python check_payload.py --update   # accept the current payload as expected,
                                       # after the unpack check has passed
"""

import os
import struct
import subprocess
import sys

BASE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(BASE, "_check_payload.exe")
BASELINE = os.path.join(BASE, "payload_expected.txt")
PAYLOAD = os.path.join(BASE, "payload.bin")
LIBS = ["-lcomctl32", "-lshell32", "-lole32", "-loleaut32", "-luuid",
        "-ladvapi32", "-lcomdlg32", "-lshlwapi", "-lgdi32", "-luser32"]

HEADER = (
    "# Expected payload content: one file per line, path and unpacked size in\n"
    "# bytes, separated by a tab. check_payload.py fails when payload.bin stops\n"
    "# matching this list, so a payload that silently loses (or gains) files is\n"
    "# caught. To accept the current payload: python check_payload.py --update\n"
)


PACK = "--no-pack" not in sys.argv
UPDATE = "--update" in sys.argv
TOTAL = 4 if PACK else 3
step = 1

# Keep our step lines in order with the compiler and harness output.
sys.stdout.reconfigure(line_buffering=True)


def run(cmd):
    return subprocess.run(cmd, cwd=BASE).returncode


def read_payload():
    """[(path, unpacked size)] straight from payload.bin's ZSP3 index."""
    data = open(PAYLOAD, "rb").read()
    if data[:4] != b"ZSP3":
        raise SystemExit("payload.bin is not a ZSP3 container")
    count = struct.unpack_from("<I", data, 4)[0]
    pos, entries = 8, []
    for _ in range(count):
        n = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        path = data[pos:pos + n].decode("utf-8")
        pos += n
        pos += 1                                     # method
        pos += 4                                     # crc
        raw, comp = struct.unpack_from("<QQ", data, pos)
        pos += 16 + comp
        entries.append((path, raw))
    return entries


def read_baseline():
    if not os.path.exists(BASELINE):
        return None
    entries = []
    with open(BASELINE, encoding="utf-8") as fh:
        for line in fh.read().splitlines():
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            path, size = line.rsplit("\t", 1)
            entries.append((path, int(size)))
    return entries


def write_baseline(entries):
    lines = [HEADER]
    for path, size in sorted(entries):
        lines.append("%s\t%d\n" % (path, size))
    with open(BASELINE, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("".join(lines))


def compare(expected, actual):
    exp, act = dict(expected), dict(actual)
    missing = sorted(set(exp) - set(act))
    added = sorted(set(act) - set(exp))
    resized = sorted(p for p in set(exp) & set(act) if exp[p] != act[p])
    return missing, added, resized


def report(missing, added, resized):
    for path in missing:
        print("  FAIL  missing from payload: %s" % path)
    for path in added:
        print("  FAIL  not in the baseline: %s" % path)
    for path in resized:
        print("  FAIL  size changed: %s" % path)


if PACK:
    print("[%d/%d] packing payload.bin (pack.py)" % (step, TOTAL))
    if run([sys.executable, "pack.py"]) != 0:
        sys.exit("pack.py failed; fix that before checking the payload")
    step += 1

actual = read_payload()

print("[%d/%d] compiling check_payload.cpp" % (step, TOTAL)); step += 1
try:
    rc = run(["g++", "-O2", "check_payload.cpp", "-o", EXE] + LIBS)
except FileNotFoundError:
    sys.exit("g++ not found: this check needs the same MinGW toolchain as the build")
if rc != 0:
    sys.exit("check_payload.cpp did not compile")

print("[%d/%d] checking entries unpack intact" % (step, TOTAL)); step += 1
try:
    unpack_rc = run([EXE])
finally:
    if os.path.exists(EXE):
        os.remove(EXE)

if UPDATE:
    if unpack_rc != 0:
        sys.exit("refusing to update the baseline: the payload does not unpack cleanly")
    previous = read_baseline()
    write_baseline(actual)
    print("[%d/%d] baseline updated: %d files -> %s" % (step, TOTAL, len(actual), os.path.basename(BASELINE)))
    if previous is not None:
        missing, added, resized = compare(previous, actual)
        report(missing, added, resized)
        if missing or added or resized:
            print("      %d removed, %d added, %d resized" % (len(missing), len(added), len(resized)))
    sys.exit(0)

print("[%d/%d] checking payload against %s" % (step, TOTAL, os.path.basename(BASELINE)))
expected = read_baseline()
if expected is None:
    print("  FAIL  no baseline yet; run: python check_payload.py --update")
    sys.exit(1)

missing, added, resized = compare(expected, actual)
if missing or added or resized:
    report(missing, added, resized)
    print("\nFAILED: payload content changed (%d removed, %d added, %d resized)"
          % (len(missing), len(added), len(resized)))
    print("If the change is intended, run: python check_payload.py --update")
    sys.exit(1)

print("  ok    payload matches the baseline (%d files)" % len(expected))
if unpack_rc != 0:
    sys.exit(1)
print("\nPASS")
sys.exit(0)
