import ctypes
import os
import struct
import sys
import zlib

BASE = os.path.dirname(__file__)
STAGE = os.path.join(BASE, "payload_stage")
OUT = os.path.join(BASE, "payload.bin")

# Paths under payload_stage that must not go into the installer. The files stay
# on disk; they are simply skipped when packing, so the installer never extracts
# them. Keep these entries in step with what the suite actually ships: packing
# warns when an entry below no longer matches anything, which means a folder was
# renamed or moved and would otherwise start shipping again unnoticed.
EXCLUDE_DIRS = [
    # Empty for now: GameTCP/deploy was the last one and it is gone from
    # payload_stage. Add a folder here again if a parked tree reappears.
]
EXCLUDE_FILES = [
    "Internet Checker/InternetConnectionUtility.exe",        # older duplicate; WinSuite ships v1.4.0.0
    "Unused Driver Uninstaller/DriverSweeper.exe",           # parked tool, not part of the suite
]
EXCLUDE_PATTERNS = [
    # Empty for now: ZanTV's zantv-tests-*.exe binaries are gone from
    # payload_stage and would be skipped here again if they came back.
]

# Documents the wizard can put on a page or tab. These are checked for byte
# order marks that would render as an invisible character mid-text.
DOC_PREFIXES = ("license", "readme", "changes", "notices")
UTF8_BOM = b"\xef\xbb\xbf"

# Payload container: "ZSP3", file count, then per file its path, the compression
# method, a CRC-32 of the unpacked bytes, the original size, the stored size and
# the bytes. Compression is Windows' own (cabinet.dll, LZMS), the same API the
# installer unpacks with, so no compression library has to be built into either
# side. The installer checks each CRC before writing a file, so a damaged entry
# fails loudly instead of landing on disk as garbage.
PAYLOAD_MAGIC = b"ZSP3"
METHOD_STORED = 0
METHOD_MSZIP = 1
METHOD_LZMS = 2
COMPRESS_ALGORITHM_MSZIP = 2
COMPRESS_ALGORITHM_LZMS = 5

_cabinet = None


def cabinet_api():
    """cabinet.dll's CreateCompressor/Compress/CloseCompressor, loaded once."""
    global _cabinet
    if _cabinet is not None:
        return _cabinet
    cab = ctypes.WinDLL("cabinet.dll")
    create = cab.CreateCompressor
    create.restype = ctypes.c_bool
    create.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    compress = cab.Compress
    compress.restype = ctypes.c_bool
    compress.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t,
                         ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
    close = cab.CloseCompressor
    close.restype = ctypes.c_bool
    close.argtypes = [ctypes.c_void_p]
    _cabinet = (create, compress, close)
    return _cabinet


def compress_lzms(data):
    create, compress, close = cabinet_api()
    handle = ctypes.c_void_p()
    if not create(COMPRESS_ALGORITHM_LZMS, None, ctypes.byref(handle)):
        raise SystemExit("cabinet.dll: cannot create a compressor")
    try:
        buf = ctypes.create_string_buffer(len(data) + len(data) // 2 + 65536)
        out = ctypes.c_size_t(0)
        if not compress(handle, data, len(data), buf, len(buf), ctypes.byref(out)):
            raise SystemExit("cabinet.dll: compression failed")
        return buf.raw[:out.value]
    finally:
        close(handle)


def pack_entry(data):
    """(method, stored bytes) for one file; incompressible files are stored raw."""
    packed = compress_lzms(data)
    if len(packed) >= len(data):
        return METHOD_STORED, data
    return METHOD_LZMS, packed


def exclusion_rule(rel):
    """Which exclusion rule covers rel, as (kind, index), or None."""
    for i, path in enumerate(EXCLUDE_FILES):
        if rel == path:
            return ("file", i)
    for i, path in enumerate(EXCLUDE_DIRS):
        if rel == path or rel.startswith(path + "/"):
            return ("dir", i)
    for i, (prefix, stem, suffix) in enumerate(EXCLUDE_PATTERNS):
        if rel.startswith(prefix):
            name = rel.rsplit("/", 1)[-1]
            if name.startswith(stem) and name.endswith(suffix):
                return ("pattern", i)
    return None


def is_payload_document(rel):
    return rel.rsplit("/", 1)[-1].lower().startswith(DOC_PREFIXES)


def stray_bom_offsets(data):
    """Offsets of UTF-8 BOMs that are not the legitimate leading one."""
    start = len(UTF8_BOM) if data.startswith(UTF8_BOM) else 0
    offsets = []
    i = data.find(UTF8_BOM, start)
    while i != -1:
        offsets.append(i)
        i = data.find(UTF8_BOM, i + 1)
    return offsets


hits = {
    "file": [0] * len(EXCLUDE_FILES),
    "dir": [0] * len(EXCLUDE_DIRS),
    "pattern": [0] * len(EXCLUDE_PATTERNS),
}

files = []
skipped = []
for root, _, fs in os.walk(STAGE):
    for f in fs:
        fp = os.path.join(root, f)
        rel = os.path.relpath(fp, STAGE).replace(os.sep, '/')
        rule = exclusion_rule(rel)
        if rule:
            hits[rule[0]][rule[1]] += 1
            skipped.append(rel)
            continue
        files.append((rel, fp))
files.sort()

# document sanity check, before anything reaches payload.bin
documents = 0
bom_problems = []
for rel, fp in files:
    if not is_payload_document(rel):
        continue
    documents += 1
    try:
        with open(fp, "rb") as fh:
            data = fh.read()
    except OSError as e:
        bom_problems.append((rel, "could not read: %s" % e))
        continue
    for offset in stray_bom_offsets(data):
        bom_problems.append((rel, "stray BOM at offset %d" % offset))

raw_total = 0
stored_total = 0
with open(OUT, 'wb') as out:
    out.write(PAYLOAD_MAGIC)
    out.write(struct.pack('<I', len(files)))
    for rel, fp in files:
        data = open(fp, 'rb').read()
        method, body = pack_entry(data)
        rb = rel.encode('utf-8')
        out.write(struct.pack('<I', len(rb)))
        out.write(rb)
        out.write(struct.pack('<BIQQ', method, zlib.crc32(data) & 0xFFFFFFFF, len(data), len(body)))
        out.write(body)
        raw_total += len(data)
        stored_total += len(body)

warnings = []
for i, path in enumerate(EXCLUDE_FILES):
    if hits["file"][i] == 0:
        warnings.append('excluded file not found: "%s"' % path)
for i, path in enumerate(EXCLUDE_DIRS):
    if hits["dir"][i] == 0:
        warnings.append('excluded folder has no files: "%s"' % path)
for i, (prefix, stem, suffix) in enumerate(EXCLUDE_PATTERNS):
    if hits["pattern"][i] == 0:
        warnings.append('excluded pattern matched nothing: "%s%s*%s"' % (prefix, stem, suffix))

size = os.path.getsize(OUT)
print("payload files:", len(files), "skipped:", len(skipped),
      "documents:", documents,
      "warnings:", len(warnings) + len(bom_problems),
      "raw MB:", round(raw_total / 1048576, 2),
      "size MB:", round(size / 1048576, 2),
      "ratio:", round(raw_total / size, 2) if size else 0)
for s in skipped:
    print("  skipped:", s)
for w in warnings:
    print("WARNING: %s" % w, file=sys.stderr)
    print("WARNING: that entry no longer exists in payload_stage -- if it was renamed or "
          "moved it is shipping again; update the exclusion lists in pack.py.", file=sys.stderr)
for rel, detail in bom_problems:
    print("WARNING: document has a stray UTF-8 BOM: %s (%s)" % (rel, detail), file=sys.stderr)
    print("WARNING: only a BOM at the very start of the file is legitimate; the wizard page "
          "will show an invisible character until it is removed.", file=sys.stderr)
