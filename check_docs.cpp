// Checks that the wizard shows the payload's top-level documents instead of an
// application's own copies. Run it through check_docs.py, which packs payload.bin
// first.
//
// The real selection code is included, not reimplemented, so this catches the
// regression that already slipped through twice: nested app docs winning.

#define wWinMain zsp_installer_wWinMain
#include "installer.cpp"
#undef wWinMain

#include <cstdio>

static int g_failures = 0;

static void Check(bool ok, const char* what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// A minimal ZSP1 image, so the preference can be tested without a real payload.
static std::string MakePayload(const std::vector<std::pair<const char*, const char*>>& files) {
    std::string out = "ZSP3";
    uint32_t count = (uint32_t)files.size();
    out.append((const char*)&count, 4);
    for (const auto& f : files) {
        uint32_t len = (uint32_t)strlen(f.first);
        out.append((const char*)&len, 4);
        out.append(f.first, len);
        uint64_t size = (uint64_t)strlen(f.second);
        uint32_t crc = Crc32((const unsigned char*)f.second, (size_t)size);
        out.push_back((char)PAYLOAD_STORED);
        out.append((const char*)&crc, 4);
        out.append((const char*)&size, 8);   // original size
        out.append((const char*)&size, 8);   // stored size: these entries are stored
        out.append(f.second, (size_t)size);
    }
    return out;
}

// What FindDoc picks for one document kind, plus how many nested copies exist.
static std::wstring Chosen(const wchar_t* prefix, bool* topLevel, int* nested) {
    *nested = 0;
    for (size_t i = 0; i < g_docs.size(); ++i) {
        if (g_docs[i].topLevel) continue;
        std::wstring lower = g_docs[i].name;
        for (auto& c : lower) c = (wchar_t)towlower(c);
        if (lower.rfind(prefix, 0) == 0) ++*nested;
    }
    int idx = FindDoc(prefix);
    if (idx < 0) {
        *topLevel = false;
        return L"(none)";
    }
    *topLevel = g_docs[idx].topLevel;
    return g_docs[idx].name;
}

static void SyntheticTests() {
    printf("synthetic payload\n");
    bool top;
    int nested;

    std::string nestedOnly = MakePayload({ { "ZanTV/README.md", "# app readme" } });
    ScanPayloadDocsFrom((const unsigned char*)nestedOnly.data(), nestedOnly.size());
    std::wstring name = Chosen(L"readme", &top, &nested);
    Check(nested == 1, "the nested copy is the only candidate");
    Check(!top && name == L"README.md", "a nested README is still used when nothing else exists");

    std::string both = MakePayload({
        { "ZanTV/README.md", "# app readme" },
        { "README.MD", "# suite readme" },
    });
    ScanPayloadDocsFrom((const unsigned char*)both.data(), both.size());
    name = Chosen(L"readme", &top, &nested);
    Check(nested == 1, "an app copy is present to compete with");
    Check(top && name == L"README.MD", "the top-level README wins over the app copy");

    std::string all = MakePayload({
        { "ZanTV/README.md", "nested" },
        { "Zanbar/CHANGES.md", "nested" },
        { "OSDMic/LICENSE.md", "nested" },
        { "Statihlp/NOTICES.md", "nested" },
        { "README.MD", "top" },
        { "CHANGES.MD", "top" },
        { "LICENSE.MD", "top" },
        { "NOTICES.MD", "top" },
    });
    ScanPayloadDocsFrom((const unsigned char*)all.data(), all.size());
    const wchar_t* kinds[] = { L"license", L"readme", L"changes", L"notices" };
    for (const wchar_t* prefix : kinds) {
        name = Chosen(prefix, &top, &nested);
        char msg[160];
        snprintf(msg, sizeof(msg), "%ls: top-level document chosen over %d nested copies", prefix, nested);
        Check(top && nested > 0, msg);
    }
}

static void RealPayloadTest() {
    printf("payload.bin\n");
    FILE* f = fopen("payload.bin", "rb");
    if (!f) {
        Check(false, "payload.bin exists (run check_docs.py, which packs it first)");
        return;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string bytes(size > 0 ? (size_t)size : 0, '\0');
    size_t read = bytes.empty() ? 0 : fread(&bytes[0], 1, bytes.size(), f);
    fclose(f);
    bytes.resize(read);

    ScanPayloadDocsFrom((const unsigned char*)bytes.data(), bytes.size());
    printf("  %d documents in the payload\n", (int)g_docs.size());

    const wchar_t* kinds[] = { L"license", L"readme", L"changes", L"notices" };
    for (const wchar_t* prefix : kinds) {
        bool top;
        int nested;
        std::wstring name = Chosen(prefix, &top, &nested);
        printf("  %-7ls -> %-14ls (%d nested copies)\n", prefix, name.c_str(), nested);
        char msg[160];
        snprintf(msg, sizeof(msg), "%ls: the wizard picks a top-level document", prefix);
        Check(top, msg);
    }
}

int main() {
    SyntheticTests();
    RealPayloadTest();
    printf(g_failures ? "\nFAILED: %d check(s)\n" : "\nPASS\n", g_failures);
    return g_failures ? 1 : 0;
}
