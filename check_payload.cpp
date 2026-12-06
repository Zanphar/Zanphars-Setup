// Checks the packed payload: every entry must unpack to the file on disk, and a
// damaged entry must be rejected instead of being written out. Run it through
// check_payload.py, which packs payload.bin first.

#define wWinMain zsp_installer_wWinMain
#include "installer.cpp"
#undef wWinMain

#include <cstdio>

static int g_failures = 0;

static void Check(bool ok, const char* what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static bool ReadWhole(const std::string& path, std::string& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.assign(size > 0 ? (size_t)size : 0, '\0');
    size_t got = out.empty() ? 0 : fread(&out[0], 1, out.size(), f);
    fclose(f);
    out.resize(got);
    return true;
}

// Unpacks entry `index` from `image`; true when the entry was accepted.
static bool Accepts(const std::string& image, size_t index, std::wstring& why) {
    std::vector<PayloadEntry> entries;
    if (!ParsePayload((const unsigned char*)image.data(), image.size(), entries, why)) return false;
    if (index >= entries.size()) return false;
    std::string out;
    return ReadEntry(entries[index], out, why);
}

int main() {
    std::string bytes;
    if (!ReadWhole("payload.bin", bytes)) {
        printf("no payload.bin\n");
        return 2;
    }

    printf("round trip\n");
    std::vector<PayloadEntry> entries;
    std::wstring err;
    if (!ParsePayload((const unsigned char*)bytes.data(), bytes.size(), entries, err)) {
        printf("  FAIL  payload.bin parses: %ls\n\nFAILED\n", err.c_str());
        return 1;
    }
    Check(true, "payload.bin parses");

    int bad = 0;
    unsigned long long raw = 0;
    for (const PayloadEntry& e : entries) {
        std::string out;
        std::wstring derr;
        if (!ReadEntry(e, out, derr)) {
            printf("    cannot unpack %s: %ls\n", e.path.c_str(), derr.c_str());
            ++bad;
            continue;
        }
        std::string disk;
        if (!ReadWhole("payload_stage/" + e.path, disk)) {
            printf("    missing on disk: %s\n", e.path.c_str());
            ++bad;
            continue;
        }
        if (disk != out) {
            printf("    content mismatch: %s\n", e.path.c_str());
            ++bad;
        }
        raw += e.rawSize;
    }
    printf("    %d entries, %.2f MB raw, %d problem(s)\n", (int)entries.size(), raw / 1048576.0, bad);
    Check(bad == 0, "every entry unpacks byte-identically to payload_stage");

    printf("corruption\n");
    size_t last = entries.size() - 1;
    size_t dataOff = (size_t)(entries[last].data - (const unsigned char*)bytes.data());

    std::string flipped = bytes;
    flipped[dataOff + entries[last].compSize / 2] ^= 0x5A;
    Check(!Accepts(flipped, last, err), "a flipped byte inside an entry is rejected");

    std::string crcBroken = bytes;
    crcBroken[dataOff - 20] ^= 0xFF;   // path length/path/method/crc/raw size/stored size precede the data
    Check(!Accepts(crcBroken, last, err), "a wrong checksum is rejected");

    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].method != PAYLOAD_STORED || entries[i].rawSize == 0) continue;
        std::string stored = bytes;
        size_t off = (size_t)(entries[i].data - (const unsigned char*)bytes.data());
        stored[off] ^= 0xFF;
        Check(!Accepts(stored, i, err), "a flipped byte in a stored entry is rejected");
        break;
    }

    std::string truncated = bytes.substr(0, bytes.size() - 8);
    std::vector<PayloadEntry> tEntries;
    std::wstring terr;
    Check(!ParsePayload((const unsigned char*)truncated.data(), truncated.size(), tEntries, terr),
          "a truncated payload is rejected");

    printf(g_failures ? "\nFAILED: %d check(s)\n" : "\nPASS\n", g_failures);
    return g_failures ? 1 : 0;
}
