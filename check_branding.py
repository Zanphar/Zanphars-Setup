"""Fail when the produced exe does not carry the current Setup.ini.

The installer embeds Setup.ini as RCDATA 102 and uses a Setup.ini beside the exe
when there is one. The values are therefore compiled in: an exe built before a
Setup.ini edit keeps the old branding (name, slogan, version, licence) until it
is rebuilt, which is exactly what happened once already.

This reads the copy inside the exe straight out of its resource table and
compares it with Setup.ini on disk, so a stale exe cannot ship. Comparing bytes
alone would still pass a misspelled key, which the installer silently ignores,
or accept a file that lost one of the seven values, so the keys themselves are
checked too: every key must be one installer.cpp reads, and all seven must be
present (the Version/Publisher aliases count for AppVersion/AppPublisher).

Usage:
    python check_branding.py                      # the exe just built, or the published
                                                  # copy beside this project folder
    python check_branding.py path\\to\\setup.exe    # any built exe
"""

import os
import struct
import sys

BASE = os.path.dirname(os.path.abspath(__file__))
SETUP_INI = os.path.join(BASE, "Setup.ini")

RT_RCDATA = 10
IDR_SETUP_INI = 102

# What installer.cpp's ApplySetupKey reads: anything else is ignored without a
# word, so a typo would show the built-in default. Keep this in step with that
# function.
ALIASES = {"Version": "AppVersion", "Publisher": "AppPublisher"}
RECOGNISED = {"AppName", "ProductName", "Slogan", "AppVersion", "Version",
              "License", "AppPublisher", "Publisher", "DefaultDir"}
REQUIRED = ["AppName", "ProductName", "Slogan", "AppVersion", "License",
            "AppPublisher", "DefaultDir"]


class ExeError(Exception):
    """The file cannot be read as a PE image with a resource table."""


def u16(data, off):
    return struct.unpack_from("<H", data, off)[0]


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def parse_ini(text):
    """[Setup] values, read the way installer.cpp's ParseSetupIni reads them."""
    values, order, in_setup = {}, [], True
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in ";#":
            continue
        if line.startswith("["):
            close = line.find("]")
            section = line[1:close] if close >= 0 else line[1:]
            in_setup = section.strip() == "Setup"
            continue
        if not in_setup or "=" not in line:
            continue
        key, value = line.split("=", 1)
        key, value = key.strip(), value.strip()
        if not value:
            continue
        if key not in values:
            order.append(key)
        values[key] = value
    return values, order


def pe_sections(data):
    """(resource directory RVA, its size, [(VA, virtual size, raw offset, raw size)])."""
    if data[:2] != b"MZ":
        raise ExeError("not an executable: no MZ header")
    e_lfanew = u32(data, 0x3C)
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise ExeError("not an executable: no PE signature")
    coff = e_lfanew + 4
    count = u16(data, coff + 2)
    opt_size = u16(data, coff + 16)
    opt = coff + 20
    magic = u16(data, opt)
    if magic not in (0x10B, 0x20B):
        raise ExeError("unknown optional header magic 0x%X" % magic)
    dirs = opt + (96 if magic == 0x10B else 112)
    res_rva, res_size = u32(data, dirs + 16), u32(data, dirs + 20)
    if res_rva == 0:
        raise ExeError("the exe has no resource directory")
    table = opt + opt_size
    sections = []
    for i in range(count):
        off = table + i * 40
        va = u32(data, off + 12)
        vsize = u32(data, off + 8)
        raw_size = u32(data, off + 16)
        raw_ptr = u32(data, off + 20)
        sections.append((va, vsize, raw_ptr, raw_size))
    return res_rva, res_size, sections


def rva_to_offset(rva, sections):
    for va, vsize, raw_ptr, raw_size in sections:
        if va <= rva < va + max(vsize, raw_size):
            return raw_ptr + (rva - va)
    raise ExeError("RVA 0x%X falls outside every section" % rva)


def embedded_setup_ini(data):
    """The RCDATA 102 bytes the exe was built with, or None."""
    res_rva, _res_size, sections = pe_sections(data)
    res_base = rva_to_offset(res_rva, sections)

    def entries(dir_offset):
        off = res_base + dir_offset
        count = u16(data, off + 12) + u16(data, off + 14)
        for i in range(count):
            entry = off + 16 + i * 8
            name = u32(data, entry)
            child = u32(data, entry + 4)
            yield name, child

    def find_dir(dir_offset, want_id):
        for name, child in entries(dir_offset):
            if not name & 0x80000000 and name == want_id and child & 0x80000000:
                return child & 0x7FFFFFFF
        return None

    type_dir = find_dir(0, RT_RCDATA)
    if type_dir is None:
        return None
    name_dir = find_dir(type_dir, IDR_SETUP_INI)
    if name_dir is None:
        return None
    for _lang, child in entries(name_dir):
        if child & 0x80000000:
            continue
        entry = res_base + child
        rva, size = u32(data, entry), u32(data, entry + 4)
        offset = rva_to_offset(rva, sections)
        return data[offset:offset + size]
    return None


def main():
    if len(sys.argv) > 1:
        exe = os.path.abspath(sys.argv[1])
    else:
        # reb.bat checks the exe in place; standalone, fall back to the published copy.
        exe = os.path.join(BASE, "Zanphar's Setup.exe")
        published = os.path.join(os.path.dirname(BASE), "Zanphar's Setup.exe")
        if not os.path.isfile(exe) and os.path.isfile(published):
            exe = published

    print("Setup.ini")
    try:
        ini_bytes = open(SETUP_INI, "rb").read()
    except OSError as exc:
        print("  FAIL  cannot read %s: %s" % (SETUP_INI, exc))
        print("\nFAILED: 1 check")
        return 1
    ini_text = ini_bytes.decode("utf-8-sig", "replace")
    values, order = parse_ini(ini_text)
    if not values:
        print("  FAIL  no [Setup] values found in Setup.ini")
        return 1
    print("  ok    %d values: %s" % (len(values), ", ".join(order)))

    problems = 0
    unknown = [key for key in order if key not in RECOGNISED]
    for key in unknown:
        print('  FAIL  unknown key "%s": the installer ignores it, so check the spelling' % key)
    if not unknown:
        print("  ok    every key is one the installer reads")
    problems += len(unknown)

    present = {ALIASES.get(key, key) for key in values}
    missing = [key for key in REQUIRED if key not in present]
    for key in missing:
        print("  FAIL  missing %s: the installer would fall back to its built-in default" % key)
    if not missing:
        print("  ok    all seven values are present")
    problems += len(missing)

    if problems:
        print("\nFAILED: %d check(s)" % problems)
        return 1

    print("produced exe")
    if not os.path.isfile(exe):
        print("  FAIL  not found: %s" % exe)
        print("\nFAILED: 1 check")
        return 1
    try:
        data = open(exe, "rb").read()
        embedded = embedded_setup_ini(data)
    except ExeError as exc:
        print("  FAIL  cannot read the resources of %s: %s" % (os.path.basename(exe), exc))
        print("\nFAILED: 1 check")
        return 1
    except (OSError, struct.error, ValueError) as exc:
        # A truncated or damaged file: report it, do not traceback at the user.
        print("  FAIL  %s is not a readable exe: %s" % (os.path.basename(exe), exc))
        print("\nFAILED: 1 check")
        return 1

    if embedded is None:
        print("  FAIL  no Setup.ini resource (RCDATA %d) in %s" % (IDR_SETUP_INI, os.path.basename(exe)))
        print("\nFAILED: 1 check")
        return 1

    if embedded == ini_bytes:
        print("  ok    the embedded copy is this Setup.ini (%d bytes)" % len(ini_bytes))
        print("\nPASS")
        return 0

    built, built_order = parse_ini(embedded.decode("utf-8-sig", "replace"))
    print("  FAIL  the exe carries a different Setup.ini: it was built before the last edit")
    for key in sorted(set(values) | set(built)):
        old, new = built.get(key), values.get(key)
        if old != new:
            print("          %-12s exe: %-32s Setup.ini: %s"
                  % (key, "(%s)" % old if old is None else old, "(%s)" % new if new is None else new))
    print("\nFAILED: 1 check")
    return 1


if __name__ == "__main__":
    sys.exit(main())
