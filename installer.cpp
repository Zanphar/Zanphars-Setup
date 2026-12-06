/* 
 * Copyright © 1992-2027 Charles McDonald. All rights reserved.
*/

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <richedit.h>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cstdint>
#include <cstring>
#include <algorithm>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shlwapi.lib")

#define IDR_PAYLOAD 101
#define IDR_SETUP_INI 102
#define IDR_UNINSTALLER 103
#define IDI_APPICON 201
#define IDC_DEST_EDIT 1004
#define IDC_BROWSE 1005
#define IDC_SHORTCUTS 1006
#define IDC_INSTALL 1007
#define IDC_CANCEL 1008
#define IDC_UNINSTALL 1012
#define IDC_DOC_BASE 1020
#define IDC_ACCEPT 1030
#define IDC_BACK 1013
#define IDC_DECLINE 1031
#define IDC_LICENSE_VIEW 1040
#define IDC_INFO_VIEW 1041
#define IDC_PROGRESS 1009
#define IDC_STATUS 1010
#define WM_INSTALL_DONE (WM_USER + 10)
#define WM_INSTALL_FAIL (WM_USER + 11)

static std::wstring g_appName = L"Zanphar's Setup";
static const wchar_t* REG_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZanpharSetup";
static const wchar_t* UNINSTALLER_NAME = L"ZanpharSuiteUninstaller.exe";
static const wchar_t* INSTALL_MANIFEST = L"ZanpharSuite.files";

static const int WIN_W = 860;
static const int WIN_H = 620;
static const int SIDE_W = 250;

static HWND g_hwnd = nullptr;
static HWND g_progress = nullptr;
static HWND g_status = nullptr;
static HWND g_editDest = nullptr;
static HWND g_btnInstall = nullptr;
static std::wstring g_lastError;
static bool g_alreadyInstalled = false;
static std::wstring g_installedDir;
struct DocFile { std::wstring name; std::wstring content; bool topLevel = false; };
static std::vector<DocFile> g_docs;

// Document buttons appear in this order: LICENSE, README, CHANGES, NOTICES.
static int DocRank(const std::wstring& name) {
    std::wstring lower = name;
    for (auto& ch : lower) ch = (wchar_t)towlower(ch);
    if (lower.rfind(L"license", 0) == 0) return 0;
    if (lower.rfind(L"readme", 0) == 0) return 1;
    if (lower.rfind(L"changes", 0) == 0) return 2;
    if (lower.rfind(L"notices", 0) == 0) return 3;
    return 4;
}
static HBRUSH g_contentBrush = nullptr;

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static std::wstring GetModuleDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p = buf;
    size_t pos = p.find_last_of(L"\\/");
    if (pos != std::wstring::npos) p = p.substr(0, pos);
    return p;
}

// ---------- Setup.ini branding ----------
// The installer's wording comes from Setup.ini: the embedded copy normally,
// or a Setup.ini sitting next to the .exe. Anything missing falls back to the
// defaults below.

struct SetupInfo {
    std::wstring title;
    std::wstring product;
    std::wstring slogan;
    std::wstring version;
    std::wstring license;
    std::wstring publisher;
    std::wstring defaultDir;
};

static SetupInfo g_info = {
    L"Zanphar's Setup",
    L"Zanphar's Suite",
    L"Installer",
    L"1.0.0",
    L"BSD 3-Clause",
    L"Zanphar",
    L"C:\\Program Files\\Zanphar's Suite"
};

static std::wstring TrimText(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

static void ApplySetupKey(const std::wstring& key, const std::wstring& value) {
    if (value.empty()) return;
    if (key == L"AppName") g_info.title = value;
    else if (key == L"ProductName") g_info.product = value;
    else if (key == L"Slogan") g_info.slogan = value;
    else if (key == L"AppVersion" || key == L"Version") g_info.version = value;
    else if (key == L"License") g_info.license = value;
    else if (key == L"AppPublisher" || key == L"Publisher") g_info.publisher = value;
    else if (key == L"DefaultDir") g_info.defaultDir = value;
}

static void ParseSetupIni(const std::wstring& text) {
    bool inSetup = true;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find(L'\n', pos);
        if (nl == std::wstring::npos) nl = text.size();
        std::wstring line = TrimText(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        if (line[0] == L'[') {
            size_t close = line.find(L']');
            std::wstring section = TrimText(line.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1));
            inSetup = (section == L"Setup");
            continue;
        }
        if (!inSetup) continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        ApplySetupKey(TrimText(line.substr(0, eq)), TrimText(line.substr(eq + 1)));
    }
}

static bool ReadSetupIniFile(const std::wstring& path, std::wstring& out) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(hFile, nullptr);
    if (size == 0 || size > 64 * 1024) { CloseHandle(hFile); return false; }
    std::string bytes(size, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(hFile, &bytes[0], size, &read, nullptr);
    CloseHandle(hFile);
    if (!ok) return false;
    bytes.resize(read);
    out = Utf8ToWide(bytes);
    return true;
}

static bool ReadSetupIniResource(std::wstring& out) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_SETUP_INI), MAKEINTRESOURCEW(10));
    if (!hRes) return false;
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) return false;
    DWORD size = SizeofResource(nullptr, hRes);
    const unsigned char* data = (const unsigned char*)LockResource(hGlob);
    if (!data || size == 0) return false;
    out = Utf8ToWide(std::string((const char*)data, size));
    return true;
}

static void LoadSetupInfo() {
    std::wstring text;
    bool have = ReadSetupIniFile(GetModuleDir() + L"\\Setup.ini", text);
    if (!have) have = ReadSetupIniResource(text);
    if (!have) return;
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    ParseSetupIni(text);
    g_appName = g_info.title;
}

// ---------- Payload container ----------
// "ZSP3": a file count, then per file its path, the compression method, a
// CRC-32 of the unpacked bytes, the original size, the stored size and the
// bytes. Entries are unpacked with Windows' own decompressor (cabinet.dll),
// so this exe carries no compressor.
struct PayloadEntry {
    std::string path;
    unsigned char method = 0;
    uint32_t crc = 0;
    uint64_t rawSize = 0;
    uint64_t compSize = 0;
    const unsigned char* data = nullptr;
};

enum { PAYLOAD_STORED = 0, PAYLOAD_MSZIP = 1, PAYLOAD_LZMS = 2 };

static uint32_t ReadU32(const unsigned char* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

static uint64_t ReadU64(const unsigned char* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

// CRC-32 (the zlib/PKZIP polynomial), so a damaged entry is caught instead
// of being written out as garbage.
static uint32_t Crc32(const unsigned char* data, size_t size) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// Method byte, CRC and the two sizes: everything after the path.
static const size_t kEntryTrailer = 1 + 4 + 8 + 8;

static bool ParsePayload(const unsigned char* data, size_t total, std::vector<PayloadEntry>& out, std::wstring& err) {
    out.clear();
    if (!data || total < 8 || std::memcmp(data, "ZSP3", 4) != 0) { err = L"Not a ZSP3 payload."; return false; }
    uint32_t count = ReadU32(data + 4);
    size_t pos = 8;
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 4 > total) { err = L"Truncated payload (path len)."; return false; }
        uint32_t pathLen = ReadU32(data + pos);
        pos += 4;
        if (pos + pathLen > total) { err = L"Truncated payload (path)."; return false; }
        PayloadEntry e;
        e.path.assign((const char*)(data + pos), pathLen);
        pos += pathLen;
        if (pos + kEntryTrailer > total) { err = L"Truncated payload (sizes)."; return false; }
        e.method = data[pos];
        pos += 1;
        e.crc = ReadU32(data + pos);
        pos += 4;
        e.rawSize = ReadU64(data + pos);
        pos += 8;
        e.compSize = ReadU64(data + pos);
        pos += 8;
        if (e.compSize > (uint64_t)(total - pos)) { err = L"Truncated payload (data)."; return false; }
        e.data = data + pos;
        pos += (size_t)e.compSize;
        out.push_back(e);
    }
    return true;
}

typedef BOOL (WINAPI *CreateDecompressorFn)(DWORD, PVOID, void**);
typedef BOOL (WINAPI *DecompressFn)(void*, const void*, size_t, void*, size_t, size_t*);
typedef BOOL (WINAPI *CloseDecompressorFn)(void*);

static const DWORD COMPRESS_ALGORITHM_MSZIP = 2;
static const DWORD COMPRESS_ALGORITHM_LZMS = 5;

struct CabinetFns {
    CreateDecompressorFn create = nullptr;
    DecompressFn decompress = nullptr;
    CloseDecompressorFn close = nullptr;
    bool ready() const { return create && decompress && close; }
};

// Windows' decompressor, resolved once: pack.py compresses with the same API.
static const CabinetFns& Cabinet() {
    static CabinetFns fns = [] {
        CabinetFns f;
        if (HMODULE lib = LoadLibraryW(L"cabinet.dll")) {
            f.create = (CreateDecompressorFn)GetProcAddress(lib, "CreateDecompressor");
            f.decompress = (DecompressFn)GetProcAddress(lib, "Decompress");
            f.close = (CloseDecompressorFn)GetProcAddress(lib, "CloseDecompressor");
        }
        return f;
    }();
    return fns;
}

static bool DecompressEntry(const PayloadEntry& e, std::string& out, std::wstring& err) {
    const CabinetFns& cab = Cabinet();
    if (!cab.ready()) { err = L"cabinet.dll is unavailable."; return false; }
    void* handle = nullptr;
    DWORD algorithm = e.method == PAYLOAD_MSZIP ? COMPRESS_ALGORITHM_MSZIP : COMPRESS_ALGORITHM_LZMS;
    if (!cab.create(algorithm, nullptr, &handle)) { err = L"Cannot create a decompressor."; return false; }
    out.resize((size_t)e.rawSize);
    size_t produced = 0;
    BOOL ok = cab.decompress(handle, e.data, (size_t)e.compSize, out.empty() ? nullptr : &out[0], out.size(), &produced);
    cab.close(handle);
    if (!ok || produced != out.size()) { err = L"Cannot decompress payload entry."; out.clear(); return false; }
    return true;
}

// One payload entry as bytes: stored entries are copied, packed ones inflated,
// and either way the result has to match the checksum pack.py recorded.
static bool ReadEntry(const PayloadEntry& e, std::string& out, std::wstring& err) {
    out.clear();
    if (e.rawSize > (uint64_t)512 * 1024 * 1024) { err = L"Payload entry too large."; return false; }

    if (e.method == PAYLOAD_STORED) {
        out.assign((const char*)e.data, (size_t)e.rawSize);
    } else if (!DecompressEntry(e, out, err)) {
        return false;
    }

    if (Crc32((const unsigned char*)out.data(), out.size()) != e.crc) {
        err = L"Checksum mismatch: " + Utf8ToWide(e.path);
        out.clear();
        return false;
    }
    return true;
}

// The document entries of a payload image. Split from the resource lookup so
// check_docs.cpp can run it against payload.bin directly.
static void ScanPayloadDocsFrom(const unsigned char* data, size_t totalSize) {
    g_docs.clear();
    std::vector<PayloadEntry> entries;
    std::wstring err;
    if (!ParsePayload(data, totalSize, entries, err)) return;

    for (const PayloadEntry& e : entries) {
        std::wstring rel = Utf8ToWide(e.path);
        for (auto& c : rel) if (c == L'/') c = L'\\';
        std::wstring filename = rel;
        size_t slash = filename.find_last_of(L"\\/");
        if (slash != std::wstring::npos) filename = filename.substr(slash + 1);
        std::wstring lower = filename;
        for (auto& ch : lower) ch = (wchar_t)towlower(ch);
        bool isDoc = false;
        if (lower.rfind(L"license", 0) == 0) isDoc = true;
        if (lower.rfind(L"readme", 0) == 0) isDoc = true;
        if (lower.rfind(L"changes", 0) == 0) isDoc = true;
        if (lower.rfind(L"notices", 0) == 0) isDoc = true;
        if (!isDoc) continue;

        std::string content;
        std::wstring derr;
        if (!ReadEntry(e, content, derr)) continue;
        DocFile df;
        df.name = filename;
        df.topLevel = (rel.find(L'\\') == std::wstring::npos);
        df.content = Utf8ToWide(content);
        g_docs.push_back(df);
    }
    std::stable_sort(g_docs.begin(), g_docs.end(), [](const DocFile& a, const DocFile& b) {
        if (a.topLevel != b.topLevel) return a.topLevel;
        int ra = DocRank(a.name), rb = DocRank(b.name);
        if (ra != rb) return ra < rb;
        return a.name < b.name;
    });
}

static void ScanPayloadDocs() {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10));
    if (!hRes) return;
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) return;
    const unsigned char* data = (const unsigned char*)LockResource(hGlob);
    ScanPayloadDocsFrom(data, (size_t)SizeofResource(nullptr, hRes));
}

static void CenterWindow(HWND hwnd) {
    RECT rc; GetWindowRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int x = (sw - w) / 2;
    int y = (sh - h) / 2;
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

static bool CreateDirectoryTree(const std::wstring& path) {
    if (path.empty()) return true;
    int r = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS;
}

// What an install created, so a failed run can put the machine back the way it
// found it. Only paths that did not exist before are recorded, so a rollback
// never deletes something the user already had.
struct InstallJournal {
    std::wstring dest;
    bool destCreated = false;
    bool regKeyCreated = false;
    std::vector<std::wstring> files;
    std::vector<std::wstring> dirs;
};

static bool FileExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// Creates dir and any missing level below the destination, recording each new
// folder so the rollback can take it away again.
static bool EnsureDirectory(const std::wstring& dir, InstallJournal& journal) {
    if (dir.size() <= journal.dest.size()) return true;
    size_t pos = journal.dest.size();
    while (pos < dir.size()) {
        size_t sep = dir.find_first_of(L"\\/", pos + 1);
        if (sep == std::wstring::npos) sep = dir.size();
        std::wstring level = dir.substr(0, sep);
        DWORD attr = GetFileAttributesW(level.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(level.c_str(), nullptr)) return false;
            journal.dirs.push_back(level);
        } else if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return false;
        }
        pos = sep;
    }
    return true;
}

// Prepares the destination and starts the journal for this attempt.
static bool BeginInstall(const std::wstring& dest, InstallJournal& journal, std::wstring& err) {
    journal = InstallJournal();
    journal.dest = dest;
    while (journal.dest.size() > 3 && (journal.dest.back() == L'\\' || journal.dest.back() == L'/')) {
        journal.dest.pop_back();
    }
    if (!FileExists(journal.dest)) {
        if (!CreateDirectoryTree(journal.dest)) { err = L"Cannot create folder: " + journal.dest; return false; }
        journal.destCreated = true;
    }
    return true;
}

// Undoes everything this attempt created, deepest first. Anything that was
// already there -- including a file this attempt overwrote -- is left alone.
static void RollbackInstall(const InstallJournal& journal) {
    for (size_t i = journal.files.size(); i-- > 0;) DeleteFileW(journal.files[i].c_str());
    for (size_t i = journal.dirs.size(); i-- > 0;) RemoveDirectoryW(journal.dirs[i].c_str());
    if (journal.destCreated) RemoveDirectoryW(journal.dest.c_str());
    if (journal.regKeyCreated) RegDeleteKeyW(HKEY_LOCAL_MACHINE, REG_KEY);
}

static bool ExtractPayload(const std::wstring& dest, InstallJournal& journal, std::wstring& err) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10));
    if (!hRes) { err = L"Payload resource not found."; return false; }
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) { err = L"Failed to load payload."; return false; }
    const unsigned char* data = (const unsigned char*)LockResource(hGlob);
    DWORD totalSize = SizeofResource(nullptr, hRes);

    std::vector<PayloadEntry> entries;
    if (!ParsePayload(data, totalSize, entries, err)) return false;

    for (size_t i = 0; i < entries.size(); ++i) {
        const PayloadEntry& e = entries[i];
        std::wstring rel = Utf8ToWide(e.path);
        for (auto& c : rel) if (c == L'/') c = L'\\';
        std::wstring full = dest + L"\\" + rel;

        std::wstring parent = full;
        size_t slash = parent.find_last_of(L"\\/");
        if (slash != std::wstring::npos) parent = parent.substr(0, slash);
        if (!EnsureDirectory(parent, journal)) { err = L"Cannot create directory: " + parent; return false; }

        std::string bytes;
        if (!ReadEntry(e, bytes, err)) { err = L"Cannot unpack " + rel + L": " + err; return false; }

        bool existed = FileExists(full);
        HANDLE hFile = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) { err = L"Cannot create file: " + full; return false; }
        if (!existed) journal.files.push_back(full);   // recorded before writing, so a partial file is removed too
        DWORD written = 0;
        BOOL ok = bytes.empty() || (WriteFile(hFile, bytes.data(), (DWORD)bytes.size(), &written, nullptr) && written == bytes.size());
        CloseHandle(hFile);
        if (!ok) { err = L"Write failed: " + full; return false; }

        if (g_progress) {
            int pct = (int)((i + 1) * 100ULL / entries.size());
            SendMessageW(g_progress, PBM_SETPOS, pct, 0);
        }
        if (g_status) {
            std::wstring msg = L"Extracting: " + rel.substr(rel.find_last_of(L"\\") + 1);
            SetWindowTextW(g_status, msg.c_str());
        }
    }
    return true;
}

// The uninstaller is a small standalone stub compiled into this exe as a
// resource. Writing it out keeps the installed tree free of a second copy of
// the payload-carrying installer.
static bool WriteUninstallerStub(const std::wstring& dest, InstallJournal& journal, std::wstring& err) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_UNINSTALLER), MAKEINTRESOURCEW(10));
    if (!hRes) { err = L"Uninstaller resource not found."; return false; }
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) { err = L"Failed to load the uninstaller."; return false; }
    const unsigned char* data = (const unsigned char*)LockResource(hGlob);
    DWORD size = SizeofResource(nullptr, hRes);
    if (!data || size == 0) { err = L"Invalid uninstaller resource."; return false; }

    std::wstring path = dest + L"\\" + UNINSTALLER_NAME;
    bool existed = FileExists(path);
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) { err = L"Cannot create file: " + path; return false; }
    if (!existed) journal.files.push_back(path);
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, data, size, &written, nullptr) && written == size;
    CloseHandle(hFile);
    if (!ok) { err = L"Cannot write file: " + path; return false; }
    return true;
}

// The list of paths this install wrote, kept beside them. Uninstall deletes
// exactly these files, so a folder that also holds other files -- even a wrong
// InstallLocation such as C:\Program Files -- cannot be wiped by mistake.
static bool WriteInstallManifest(const std::wstring& dest, InstallJournal& journal, std::wstring& err) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10));
    if (!hRes) { err = L"Payload resource not found."; return false; }
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) { err = L"Failed to load payload."; return false; }
    const unsigned char* data = (const unsigned char*)LockResource(hGlob);
    DWORD totalSize = SizeofResource(nullptr, hRes);

    std::vector<PayloadEntry> entries;
    if (!ParsePayload(data, totalSize, entries, err)) return false;

    std::string text;
    text += "ZanpharSuiteUninstaller.exe\n";   // UNINSTALLER_NAME
    text += "ZanpharSuite.files\n";            // INSTALL_MANIFEST
    for (const PayloadEntry& e : entries) {
        text += e.path;
        text += '\n';
    }

    std::wstring path = dest + L"\\" + INSTALL_MANIFEST;
    bool existed = FileExists(path);
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) { err = L"Cannot create file: " + path; return false; }
    if (!existed) journal.files.push_back(path);
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, text.data(), (DWORD)text.size(), &written, nullptr) && written == (DWORD)text.size();
    CloseHandle(hFile);
    if (!ok) { err = L"Cannot write file: " + path; return false; }
    return true;
}

static bool SetRegStr(HKEY hKey, const wchar_t* name, const std::wstring& val) {
    return RegSetValueExW(hKey, name, 0, REG_SZ, (const BYTE*)val.c_str(),
                          (DWORD)((val.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

static bool RegisterUninstall(const std::wstring& dest, const std::wstring& uninstallerPath, bool& createdKey) {
    HKEY hKey = nullptr;
    DWORD disp = 0;
    createdKey = false;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, &disp) != ERROR_SUCCESS) {
        return false;
    }
    createdKey = (disp == REG_CREATED_NEW_KEY);

    std::wstring uninst = L"\"" + uninstallerPath + L"\" /uninstall";
    DWORD one = 1;
    bool ok = SetRegStr(hKey, L"DisplayName", g_info.title)
        && SetRegStr(hKey, L"UninstallString", uninst)
        && SetRegStr(hKey, L"InstallLocation", dest)
        && SetRegStr(hKey, L"DisplayIcon", uninstallerPath)
        && SetRegStr(hKey, L"Publisher", g_info.publisher)
        && SetRegStr(hKey, L"DisplayVersion", g_info.version)
        && RegSetValueExW(hKey, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof(one)) == ERROR_SUCCESS
        && RegSetValueExW(hKey, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof(one)) == ERROR_SUCCESS;
    RegCloseKey(hKey);
    return ok;
}

static bool ReadRegStr(HKEY root, const wchar_t* key, const wchar_t* name, std::wstring& out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, key, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    wchar_t buf[4096];
    DWORD size = sizeof(buf);
    DWORD type = 0;
    LONG r = RegQueryValueExW(hKey, name, nullptr, &type, (BYTE*)buf, &size);
    RegCloseKey(hKey);
    if (r == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        out.assign(buf);
        return true;
    }
    return false;
}

static void CreateShortcut(const std::wstring& lnkPath, const std::wstring& target, const std::wstring& workDir) {
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&psl))) return;
    psl->SetPath(target.c_str());
    psl->SetWorkingDirectory(workDir.c_str());
    IPersistFile* ppf = nullptr;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (void**)&ppf))) {
        ppf->Save(lnkPath.c_str(), TRUE);
        ppf->Release();
    }
    psl->Release();
}

struct ShortcutEntry { std::wstring name; std::wstring target; };

// Executables that are machinery rather than something a user starts from the
// Start Menu: command-line siblings, registration and service helpers, agents,
// installers and test binaries.
static bool IsHelperExe(const std::wstring& lowerName) {
    static const wchar_t* kSkip[] = {
        L"-cli", L"cli.exe", L"test", L"uninstall", L"install", L"setup",
        L"register", L"repair", L"update", L"upgrade", L"helper", L"agent",
        L"service", L"daemon"
    };
    for (const wchar_t* s : kSkip) {
        if (lowerName.find(s) != std::wstring::npos) return true;
    }
    return false;
}

// Folder and file names compare free of case, spaces, dashes and apostrophes:
// "Zanphar's WinSuite" has to match ZanpharsWinSuite.exe.
static std::wstring NormalizeName(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (iswalnum(c)) out += (wchar_t)towlower(c);
    }
    return out;
}

// The program a folder stands for: an exe named after the folder when there is
// one, otherwise its largest non-helper exe.
static bool FindPrimaryExe(const std::wstring& dir, const std::wstring& folderName, std::wstring& target) {
    std::wstring want = NormalizeName(folderName);
    WIN32_FIND_DATAW fd;
    WIN32_FIND_DATAW largest = {};
    ULONGLONG largestSize = 0;
    bool haveLargest = false;
    std::wstring named;

    HANDLE hFind = FindFirstFileW((dir + L"\\*.exe").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return false;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        std::wstring lower = name;
        for (auto& c : lower) c = (wchar_t)towlower(c);
        if (IsHelperExe(lower)) continue;
        size_t dot = name.find_last_of(L'.');
        std::wstring base = dot == std::wstring::npos ? name : name.substr(0, dot);
        if (!want.empty() && NormalizeName(base) == want) { named = name; break; }
        ULONGLONG size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        if (size > largestSize) { largestSize = size; largest = fd; haveLargest = true; }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);

    if (!named.empty()) target = dir + L"\\" + named;
    else if (haveLargest) target = dir + L"\\" + std::wstring(largest.cFileName);
    else return false;
    return true;
}

// The programs worth a Start Menu entry: exes in the install root (a flat
// payload) plus one per application folder, which is how the suite ships now.
static std::vector<ShortcutEntry> CollectShortcutTargets(const std::wstring& dest) {
    std::vector<ShortcutEntry> entries;
    WIN32_FIND_DATAW fd;

    HANDLE hFind = FindFirstFileW((dest + L"\\*.exe").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring file = fd.cFileName;
            if (_wcsicmp(file.c_str(), UNINSTALLER_NAME) == 0) continue;
            std::wstring lower = file;
            for (auto& c : lower) c = (wchar_t)towlower(c);
            if (IsHelperExe(lower)) continue;
            size_t dot = file.find_last_of(L'.');
            entries.push_back({ dot == std::wstring::npos ? file : file.substr(0, dot), dest + L"\\" + file });
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    std::vector<std::wstring> appDirs;
    hFind = FindFirstFileW((dest + L"\\*").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            appDirs.push_back(fd.cFileName);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    std::sort(appDirs.begin(), appDirs.end());
    for (const std::wstring& app : appDirs) {
        std::wstring target;
        if (FindPrimaryExe(dest + L"\\" + app, app, target)) entries.push_back({ app, target });
    }

    if (entries.size() > 32) entries.resize(32);
    return entries;
}

static void CreateShortcuts(const std::wstring& dest) {
    wchar_t programs[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, programs))) return;
    std::wstring smDir = std::wstring(programs) + L"\\" + g_info.title;
    CreateDirectoryTree(smDir);

    std::vector<ShortcutEntry> entries = CollectShortcutTargets(dest);
    for (const ShortcutEntry& e : entries) {
        size_t slash = e.target.find_last_of(L"\\/");
        std::wstring workDir = slash == std::wstring::npos ? dest : e.target.substr(0, slash);
        CreateShortcut(smDir + L"\\" + e.name + L".lnk", e.target, workDir);
    }
    if (entries.empty()) {
        std::wstring lnk = smDir + L"\\" + g_info.title + L".lnk";
        CreateShortcut(lnk, dest, dest);
    }
}

// ---------- Launching the installed uninstaller ----------
// Uninstalling is the stub's job, so this exe never has to uninstall itself and
// the installed tree never carries a second copy of the payload.
static void LaunchUninstaller() {
    std::wstring dir = g_installedDir.empty() ? GetModuleDir() : g_installedDir;
    std::wstring exe = dir + L"\\" + UNINSTALLER_NAME;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(g_hwnd, L"Could not find the uninstaller for this installation.", g_appName.c_str(), MB_OK | MB_ICONERROR);
        return;
    }
    DestroyWindow(g_hwnd);
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", exe.c_str(), L"/uninstall", nullptr, SW_SHOWNORMAL) <= 32) {
        MessageBoxW(nullptr, L"Could not start the uninstaller.", g_appName.c_str(), MB_OK | MB_ICONERROR);
    }
}

// ---------- Installer GUI: Inno Setup style wizard ----------

enum {
    PAGE_WELCOME,
    PAGE_LICENSE,
    PAGE_INFO,
    PAGE_DEST,
    PAGE_INSTALLING,
    PAGE_FINISHED
};

static const int CONTENT_X = SIDE_W + 30;
static const int CONTENT_W = WIN_W - (SIDE_W + 30) - 30;
static const int CONTENT_TOP = 118;
static const int BAR_TOP = 506;
static const int BTN_Y = 518;
static const int BTN_H = 36;

static std::vector<int> g_pages;
static int g_pageIndex = 0;
static int g_licenseDoc = -1;
static int g_readmeDoc = -1;
static int g_changesDoc = -1;
static int g_noticesDoc = -1;

static HWND g_licenseView = nullptr;
static HWND g_infoView = nullptr;
static HWND g_radioAccept = nullptr;
static HWND g_radioDecline = nullptr;
static HWND g_chkShortcuts = nullptr;
static HWND g_browseBtn = nullptr;
static HWND g_btnBack = nullptr;
static HWND g_btnCancel = nullptr;
static HWND g_btnUninstall = nullptr;
static HWND g_infoTabs[3] = { nullptr, nullptr, nullptr };

static void UpdatePageUI();

static int CurrentPage() {
    if (g_pages.empty()) return PAGE_WELCOME;
    if (g_pageIndex < 0) g_pageIndex = 0;
    if (g_pageIndex >= (int)g_pages.size()) g_pageIndex = (int)g_pages.size() - 1;
    return g_pages[g_pageIndex];
}

// A document at the payload root wins; a nested copy (an app's own
// README, say) is only used when the root has none.
static int FindDoc(const wchar_t* prefix) {
    int nested = -1;
    for (size_t i = 0; i < g_docs.size(); ++i) {
        std::wstring lower = g_docs[i].name;
        for (auto& ch : lower) ch = (wchar_t)towlower(ch);
        if (lower.rfind(prefix, 0) != 0) continue;
        if (g_docs[i].topLevel) return (int)i;
        if (nested < 0) nested = (int)i;
    }
    return nested;
}

static void BuildPageSequence() {
    g_licenseDoc = FindDoc(L"license");
    g_readmeDoc = FindDoc(L"readme");
    g_changesDoc = FindDoc(L"changes");
    g_noticesDoc = FindDoc(L"notices");

    g_pages.clear();
    g_pages.push_back(PAGE_WELCOME);
    if (!g_alreadyInstalled && g_licenseDoc >= 0) g_pages.push_back(PAGE_LICENSE);
    if (g_readmeDoc >= 0 || g_changesDoc >= 0 || g_noticesDoc >= 0) g_pages.push_back(PAGE_INFO);
    g_pages.push_back(PAGE_DEST);
    g_pages.push_back(PAGE_INSTALLING);
    g_pages.push_back(PAGE_FINISHED);
    g_pageIndex = 0;
}

static DWORD WINAPI InstallThreadProc(LPVOID lp) {
    struct Params { HWND hwnd; std::wstring dest; bool shortcuts; };
    Params* p = (Params*)lp;
    HWND hwnd = p->hwnd;
    std::wstring dest = p->dest;
    bool shortcuts = p->shortcuts;

    InstallJournal journal;
    std::wstring err;
    bool ok = BeginInstall(dest, journal, err);
    if (ok) dest = journal.dest;

    if (ok) ok = ExtractPayload(dest, journal, err);
    if (ok) ok = WriteUninstallerStub(dest, journal, err);
    if (ok) ok = WriteInstallManifest(dest, journal, err);
    if (ok) {
        std::wstring uninstallerPath = dest + L"\\" + UNINSTALLER_NAME;
        if (!RegisterUninstall(dest, uninstallerPath, journal.regKeyCreated)) {
            err = L"Cannot register the installation.";
            ok = false;
        }
    }
    if (!ok) {
        RollbackInstall(journal);
        g_lastError = err + L"\n\nAny files this attempt created were removed.";
        PostMessageW(hwnd, WM_INSTALL_FAIL, 0, 0);
        delete p;
        return 1;
    }
    if (shortcuts) CreateShortcuts(dest);

    PostMessageW(hwnd, WM_INSTALL_DONE, 0, 0);
    delete p;
    return 0;
}

static void OnBack();

static void OnBrowse() {
    BROWSEINFOW bi = {};
    bi.hwndOwner = g_hwnd;
    bi.lpszTitle = L"Select installation folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path)) {
            SetWindowTextW(g_editDest, path);
        }
        CoTaskMemFree(pidl);
    }
}

// ---------- Document rendering (read-only rich text) ----------

static const COLORREF DOC_BODY_COLOR = RGB(30, 41, 59);
static const COLORREF DOC_HEAD_COLOR = RGB(30, 58, 138);
static const COLORREF DOC_CODE_COLOR = RGB(51, 65, 85);

static bool EnsureRichEdit() {
    static HMODULE lib = nullptr;
    static bool tried = false;
    if (!tried) {
        lib = LoadLibraryW(L"Msftedit.dll");
        tried = true;
    }
    return lib != nullptr;
}

static void AddRun(HWND re, const std::wstring& text, int points, bool bold, bool code, COLORREF color) {
    if (text.empty()) return;
    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_SIZE | CFM_BOLD | CFM_COLOR | CFM_FACE;
    cf.yHeight = points * 20;
    cf.dwEffects = bold ? CFE_BOLD : 0;
    cf.crTextColor = color;
    lstrcpynW(cf.szFaceName, code ? L"Consolas" : L"Segoe UI", LF_FACESIZE);
    SendMessageW(re, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    SendMessageW(re, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
}

// Handles **bold** and `code` spans inside one line of markdown.
static void AddInline(HWND re, const std::wstring& text, int points, bool boldAll, COLORREF color) {
    std::wstring buf;
    bool bold = boldAll;
    size_t i = 0;
    while (i < text.size()) {
        if (i + 1 < text.size() && text[i] == L'*' && text[i + 1] == L'*') {
            if (!buf.empty()) { AddRun(re, buf, points, bold, false, color); buf.clear(); }
            bold = !bold;
            i += 2;
            continue;
        }
        if (text[i] == L'`') {
            size_t end = text.find(L'`', i + 1);
            if (end != std::wstring::npos) {
                if (!buf.empty()) { AddRun(re, buf, points, bold, false, color); buf.clear(); }
                AddRun(re, text.substr(i + 1, end - i - 1), points - 1, false, true, DOC_CODE_COLOR);
                i = end + 1;
                continue;
            }
        }
        buf += text[i++];
    }
    if (!buf.empty()) AddRun(re, buf, points, bold, false, color);
}

static void RenderMarkdown(HWND re, const std::wstring& markdown) {
    std::wstring text = markdown;
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    for (auto& ch : text) if (ch == L'\r') ch = L'\n';

    std::vector<std::wstring> lines;
    std::wstring cur;
    for (wchar_t ch : text) {
        if (ch == L'\n') { lines.push_back(cur); cur.clear(); }
        else cur += ch;
    }
    if (!cur.empty()) lines.push_back(cur);

    for (size_t i = 0; i < lines.size(); ++i) {
        std::wstring line = lines[i];
        while (!line.empty() && (line.back() == L' ' || line.back() == L'\t')) line.pop_back();

        if (!line.empty() && line[0] == L'#') {
            int level = 0;
            while (level < (int)line.size() && line[level] == L'#') level++;
            if (level <= 3 && level < (int)line.size() && line[level] == L' ') {
                int pts = level == 1 ? 20 : (level == 2 ? 15 : 12);
                AddInline(re, line.substr(level + 1), pts, true, DOC_HEAD_COLOR);
                if (i + 1 < lines.size()) AddRun(re, L"\n", 10, false, false, DOC_BODY_COLOR);
                continue;
            }
        }
        if (line.rfind(L"- ", 0) == 0 || line.rfind(L"* ", 0) == 0) {
            AddRun(re, L"\u2022  ", 10, false, false, DOC_BODY_COLOR);
            AddInline(re, line.substr(2), 10, false, DOC_BODY_COLOR);
        } else {
            AddInline(re, line, 10, false, DOC_BODY_COLOR);
        }
        if (i + 1 < lines.size()) AddRun(re, L"\n", 10, false, false, DOC_BODY_COLOR);
    }
}

static void RenderDocInto(HWND view, int docIndex) {
    if (!view) return;
    SetWindowTextW(view, L"");
    SendMessageW(view, EM_SETSEL, 0, -1);
    if (docIndex < 0 || docIndex >= (int)g_docs.size()) return;
    SendMessageW(view, EM_EXLIMITTEXT, 0, (LPARAM)((g_docs[docIndex].content.size() + 1024) * 2));
    RenderMarkdown(view, g_docs[docIndex].content);
    SendMessageW(view, EM_SETSEL, 0, 0);
}

// ---------- Page navigation ----------

static void StartInstall() {
    wchar_t buf[MAX_PATH];
    GetWindowTextW(g_editDest, buf, MAX_PATH);
    std::wstring dest = buf;
    if (dest.empty()) {
        MessageBoxW(g_hwnd, L"Please select a destination folder.", g_appName.c_str(), MB_OK | MB_ICONWARNING);
        return;
    }

    for (size_t i = 0; i < g_pages.size(); ++i) {
        if (g_pages[i] == PAGE_INSTALLING) { g_pageIndex = (int)i; break; }
    }
    SetWindowTextW(g_status, L"Preparing...");
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    UpdatePageUI();

    bool shortcuts = g_chkShortcuts && SendMessageW(g_chkShortcuts, BM_GETCHECK, 0, 0) == BST_CHECKED;
    struct Params { HWND hwnd; std::wstring dest; bool shortcuts; };
    Params* p = new Params{ g_hwnd, dest, shortcuts };
    HANDLE hThread = CreateThread(nullptr, 0, InstallThreadProc, p, 0, nullptr);
    if (!hThread) {
        delete p;
        MessageBoxW(g_hwnd, L"Failed to start install thread.", g_appName.c_str(), MB_OK | MB_ICONERROR);
        OnBack();
        return;
    }
    CloseHandle(hThread);
}

static void OnNext() {
    int page = CurrentPage();
    if (page == PAGE_FINISHED) {
        DestroyWindow(g_hwnd);
        return;
    }
    if (page == PAGE_DEST) {
        StartInstall();
        return;
    }
    if (page == PAGE_INSTALLING) return;
    if (g_pageIndex + 1 < (int)g_pages.size()) {
        g_pageIndex++;
        UpdatePageUI();
    }
}

static void OnBack() {
    int page = CurrentPage();
    if (page == PAGE_WELCOME || page == PAGE_INSTALLING || page == PAGE_FINISHED) return;
    if (g_pageIndex > 0) {
        g_pageIndex--;
        UpdatePageUI();
    }
}

static void OnCancel() {
    int page = CurrentPage();
    if (page == PAGE_INSTALLING) return;
    if (MessageBoxW(g_hwnd, (L"Are you sure you want to exit " + g_info.title + L"?").c_str(), g_appName.c_str(),
            MB_YESNO | MB_ICONQUESTION) == IDYES) {
        DestroyWindow(g_hwnd);
    }
}

static void UpdatePageUI() {
    if (!g_hwnd) return;
    int page = CurrentPage();
    bool accepted = g_radioAccept && SendMessageW(g_radioAccept, BM_GETCHECK, 0, 0) == BST_CHECKED;

    struct Show { HWND h; bool on; };
    Show toggles[] = {
        { g_licenseView, page == PAGE_LICENSE },
        { g_infoView, page == PAGE_INFO },
        { g_radioAccept, page == PAGE_LICENSE },
        { g_radioDecline, page == PAGE_LICENSE },
        { g_editDest, page == PAGE_DEST },
        { g_browseBtn, page == PAGE_DEST },
        { g_chkShortcuts, page == PAGE_DEST },
        { g_progress, page == PAGE_INSTALLING },
        { g_status, page == PAGE_INSTALLING || page == PAGE_FINISHED },
    };
    for (auto& s : toggles) {
        if (s.h) ShowWindow(s.h, s.on ? SW_SHOW : SW_HIDE);
    }
    for (HWND h : g_infoTabs) {
        if (h) ShowWindow(h, page == PAGE_INFO ? SW_SHOW : SW_HIDE);
    }

    bool showBack = page != PAGE_WELCOME && page != PAGE_INSTALLING && page != PAGE_FINISHED;
    if (g_btnBack) {
        ShowWindow(g_btnBack, showBack ? SW_SHOW : SW_HIDE);
        EnableWindow(g_btnBack, showBack);
    }
    if (g_btnCancel) {
        ShowWindow(g_btnCancel, page == PAGE_FINISHED ? SW_HIDE : SW_SHOW);
        EnableWindow(g_btnCancel, page != PAGE_INSTALLING);
    }
    if (g_btnInstall) {
        ShowWindow(g_btnInstall, SW_SHOW);
        const wchar_t* label = L"Next >";
        if (page == PAGE_FINISHED) label = L"Finish";
        else if (page == PAGE_DEST && g_alreadyInstalled) label = L"Repair";
        SetWindowTextW(g_btnInstall, label);
        bool enabled = page != PAGE_INSTALLING && (page != PAGE_LICENSE || accepted);
        EnableWindow(g_btnInstall, enabled);
        SendMessageW(g_btnInstall, BM_SETSTYLE, enabled ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON, TRUE);
    }
    if (g_btnUninstall) {
        bool show = page != PAGE_INSTALLING && page != PAGE_FINISHED;
        ShowWindow(g_btnUninstall, show ? SW_SHOW : SW_HIDE);
        EnableWindow(g_btnUninstall, show);
    }

    InvalidateRect(g_hwnd, nullptr, TRUE);
}

// ---------- Painting ----------

static void PaintSidebar(HDC hdc) {
    for (int y = 0; y < WIN_H; ++y) {
        int r = 20 + (y * 10 / WIN_H);
        int g = 40 + (y * 20 / WIN_H);
        int b = 90 + (y * 40 / WIN_H);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(r, g, b));
        HGDIOBJ old = SelectObject(hdc, pen);
        MoveToEx(hdc, 0, y, nullptr);
        LineTo(hdc, SIDE_W, y);
        SelectObject(hdc, old);
        DeleteObject(pen);
    }
    HICON hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 64, 64, LR_DEFAULTCOLOR);
    if (hIcon) {
        DrawIconEx(hdc, (SIDE_W - 64) / 2, 60, hIcon, 64, 64, 0, nullptr, DI_NORMAL);
        DestroyIcon(hIcon);
    }
    SetBkMode(hdc, TRANSPARENT);
    HFONT titleFont = CreateFontW(20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT subFont = CreateFontW(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT verFont = CreateFontW(11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(hdc, titleFont);
    SetTextColor(hdc, RGB(255, 255, 255));
    RECT rTitle = { 0, 140, SIDE_W, 170 };
    DrawTextW(hdc, g_info.title.c_str(), -1, &rTitle, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    SelectObject(hdc, subFont);
    SetTextColor(hdc, RGB(190, 210, 255));
    RECT rSub = { 0, 172, SIDE_W, 192 };
    DrawTextW(hdc, g_info.slogan.c_str(), -1, &rSub, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    SelectObject(hdc, verFont);
    SetTextColor(hdc, RGB(160, 185, 240));
    RECT rVer = { 0, WIN_H - 40, SIDE_W, WIN_H - 20 };
    std::wstring verText = L"Version " + g_info.version;
    DrawTextW(hdc, verText.c_str(), -1, &rVer, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    SelectObject(hdc, oldFont);
    DeleteObject(titleFont);
    DeleteObject(subFont);
    DeleteObject(verFont);
}

// "Welcome to the " + name + " Setup Wizard" reads "Setup Setup" when the name
// already ends in Setup, so the word is left out in that case.
static std::wstring WelcomeHeading() {
    const std::wstring tail = L"setup";
    std::wstring lower = g_info.title;
    for (auto& c : lower) c = (wchar_t)towlower(c);
    if (lower.size() >= tail.size() && lower.compare(lower.size() - tail.size(), tail.size(), tail) == 0) {
        return L"Welcome to the " + g_info.title + L" Wizard";
    }
    return L"Welcome to the " + g_info.title + L" Setup Wizard";
}

static void PageHeading(std::wstring& heading, std::wstring& desc) {
    switch (CurrentPage()) {
    case PAGE_WELCOME:
        if (g_alreadyInstalled) {
            heading = g_info.title + L" is already installed";
            desc = L"This wizard lets you repair or remove the existing installation.";
        } else {
            heading = WelcomeHeading();
            desc = L"This will install " + g_info.product + L" on your computer.";
        }
        break;
    case PAGE_LICENSE:
        heading = L"License Agreement";
        desc = L"Please read the following license agreement carefully.";
        break;
    case PAGE_INFO:
        heading = L"Information";
        desc = L"Please read the following information before continuing.";
        break;
    case PAGE_DEST:
        heading = L"Select Destination Location";
        desc = L"Where should " + g_info.product + L" be installed?";
        break;
    case PAGE_INSTALLING:
        heading = L"Installing";
        desc = L"Please wait while " + g_info.title + L" installs " + g_info.product + L".";
        break;
    default:
        heading = L"Completing the " + g_info.title + L" Setup Wizard";
        desc = g_info.title + L" has finished installing " + g_info.product + L" on your computer.";
        break;
    }
}

static void PageBody(std::wstring& body) {
    switch (CurrentPage()) {
    case PAGE_WELCOME:
        body = g_alreadyInstalled
            ? L"Click Next to repair the installation, Uninstall to remove it, or Cancel to exit Setup."
            : L"It is recommended that you close all other applications before continuing.\r\n\r\nClick Next to continue, or Cancel to exit Setup.";
        break;
    case PAGE_FINISHED:
        body = L"Click Finish to exit Setup.";
        break;
    default:
        body.clear();
        break;
    }
}

static void PaintPage(HWND hwnd, HDC hdc) {
    RECT rc; GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    PaintSidebar(hdc);

    RECT bar = { SIDE_W, BAR_TOP, WIN_W, WIN_H };
    HBRUSH barBrush = CreateSolidBrush(RGB(248, 250, 252));
    FillRect(hdc, &bar, barBrush);
    DeleteObject(barBrush);

    HPEN line = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(hdc, line);
    MoveToEx(hdc, SIDE_W, BAR_TOP, nullptr);
    LineTo(hdc, WIN_W, BAR_TOP);
    SelectObject(hdc, oldPen);
    DeleteObject(line);

    SetBkMode(hdc, TRANSPARENT);
    HFONT h1 = CreateFontW(20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT body = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT bold = CreateFontW(13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT small = CreateFontW(11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(hdc, h1);

    std::wstring heading, desc, pageBody;
    PageHeading(heading, desc);
    PageBody(pageBody);

    SetTextColor(hdc, RGB(30, 41, 59));
    RECT rHead = { CONTENT_X, 28, CONTENT_X + CONTENT_W, 58 };
    DrawTextW(hdc, heading.c_str(), -1, &rHead, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    SelectObject(hdc, body);
    SetTextColor(hdc, RGB(100, 116, 139));
    RECT rDesc = { CONTENT_X, 60, CONTENT_X + CONTENT_W, 104 };
    DrawTextW(hdc, desc.c_str(), -1, &rDesc, DT_LEFT | DT_WORDBREAK);

    if (!pageBody.empty()) {
        SelectObject(hdc, body);
        SetTextColor(hdc, RGB(51, 65, 85));
        RECT rBody = { CONTENT_X, 130, CONTENT_X + CONTENT_W, 400 };
        DrawTextW(hdc, pageBody.c_str(), -1, &rBody, DT_LEFT | DT_WORDBREAK);
    }

    if (CurrentPage() == PAGE_DEST) {
        SelectObject(hdc, bold);
        SetTextColor(hdc, RGB(30, 41, 59));
        RECT rDest = { CONTENT_X, 128, CONTENT_X + CONTENT_W, 150 };
        DrawTextW(hdc, L"Destination folder", -1, &rDest, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    SelectObject(hdc, small);
    SetTextColor(hdc, RGB(148, 163, 184));
    RECT rFoot = { CONTENT_X, WIN_H - 46, CONTENT_X + CONTENT_W, WIN_H - 26 };
    std::wstring footText = g_info.product + L" \x2014 " + g_info.license + L" licensed software";
    DrawTextW(hdc, footText.c_str(), -1, &rFoot, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    SelectObject(hdc, oldFont);
    DeleteObject(h1);
    DeleteObject(body);
    DeleteObject(bold);
    DeleteObject(small);
}

// ---------- Main window ----------

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        HINSTANCE hInst = ((CREATESTRUCT*)lParam)->hInstance;
        HICON hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);

        HFONT uiFont = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HFONT boldFont = CreateFontW(13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        LPCWSTR viewClass = EnsureRichEdit() ? L"RICHEDIT50W" : L"EDIT";

        g_licenseView = CreateWindowExW(WS_EX_CLIENTEDGE, viewClass, L"",
            WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_NOHIDESEL | WS_TABSTOP,
            CONTENT_X, CONTENT_TOP, CONTENT_W, 280, hwnd, (HMENU)IDC_LICENSE_VIEW, hInst, nullptr);
        g_infoView = CreateWindowExW(WS_EX_CLIENTEDGE, viewClass, L"",
            WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_NOHIDESEL | WS_TABSTOP,
            CONTENT_X, CONTENT_TOP + 34, CONTENT_W, 246, hwnd, (HMENU)IDC_INFO_VIEW, hInst, nullptr);
        if (g_licenseView) {
            SendMessageW(g_licenseView, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(255, 255, 255));
            SendMessageW(g_licenseView, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(12, 12));
        }
        if (g_infoView) {
            SendMessageW(g_infoView, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(255, 255, 255));
            SendMessageW(g_infoView, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(12, 12));
        }

        if (g_licenseDoc >= 0) RenderDocInto(g_licenseView, g_licenseDoc);

        int tabDocs[3] = { g_readmeDoc, g_changesDoc, g_noticesDoc };
        const wchar_t* tabNames[3] = { L"README", L"CHANGES", L"NOTICES" };
        int tabPos = 0;
        for (int i = 0; i < 3; ++i) {
            if (tabDocs[i] < 0) continue;
            g_infoTabs[i] = CreateWindowW(L"BUTTON", tabNames[i], WS_CHILD | BS_PUSHBUTTON,
                CONTENT_X + tabPos * 116, CONTENT_TOP, 110, 28, hwnd,
                (HMENU)(INT_PTR)(IDC_DOC_BASE + i), hInst, nullptr);
            SendMessageW(g_infoTabs[i], WM_SETFONT, (WPARAM)uiFont, TRUE);
            tabPos++;
        }
        for (int i = 0; i < 3; ++i) {
            int doc[3] = { g_readmeDoc, g_changesDoc, g_noticesDoc };
            if (doc[i] >= 0) { RenderDocInto(g_infoView, doc[i]); break; }
        }

        g_radioAccept = CreateWindowW(L"BUTTON", L"I &accept the agreement",
            WS_CHILD | BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP,
            CONTENT_X, CONTENT_TOP + 292, CONTENT_W, 22, hwnd, (HMENU)IDC_ACCEPT, hInst, nullptr);
        g_radioDecline = CreateWindowW(L"BUTTON", L"I &do not accept the agreement",
            WS_CHILD | BS_AUTORADIOBUTTON,
            CONTENT_X, CONTENT_TOP + 316, CONTENT_W, 22, hwnd, (HMENU)IDC_DECLINE, hInst, nullptr);
        SendMessageW(g_radioAccept, WM_SETFONT, (WPARAM)uiFont, TRUE);
        SendMessageW(g_radioDecline, WM_SETFONT, (WPARAM)uiFont, TRUE);
        SendMessageW(g_radioAccept, BM_SETCHECK, BST_CHECKED, 0);

        g_editDest = CreateWindowW(L"EDIT", g_alreadyInstalled ? g_installedDir.c_str() : g_info.defaultDir.c_str(),
            WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
            CONTENT_X, 156, CONTENT_W - 140, 30, hwnd, (HMENU)IDC_DEST_EDIT, hInst, nullptr);
        SendMessageW(g_editDest, WM_SETFONT, (WPARAM)uiFont, TRUE);

        g_browseBtn = CreateWindowW(L"BUTTON", L"Browse...", WS_CHILD | BS_PUSHBUTTON,
            CONTENT_X + CONTENT_W - 130, 154, 130, 34, hwnd, (HMENU)IDC_BROWSE, hInst, nullptr);
        SendMessageW(g_browseBtn, WM_SETFONT, (WPARAM)uiFont, TRUE);

        g_chkShortcuts = CreateWindowW(L"BUTTON", L"Create Start Menu shortcuts", WS_CHILD | BS_AUTOCHECKBOX,
            CONTENT_X, 200, 320, 24, hwnd, (HMENU)IDC_SHORTCUTS, hInst, nullptr);
        SendMessageW(g_chkShortcuts, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(g_chkShortcuts, WM_SETFONT, (WPARAM)uiFont, TRUE);

        g_progress = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD | PBS_SMOOTH,
            CONTENT_X, 200, CONTENT_W, 18, hwnd, (HMENU)IDC_PROGRESS, hInst, nullptr);
        SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        g_status = CreateWindowW(L"STATIC", L"Ready to install.", WS_CHILD,
            CONTENT_X, 226, CONTENT_W, 20, hwnd, (HMENU)IDC_STATUS, hInst, nullptr);
        SendMessageW(g_status, WM_SETFONT, (WPARAM)uiFont, TRUE);

        g_btnBack = CreateWindowW(L"BUTTON", L"< Back", WS_CHILD | BS_PUSHBUTTON,
            WIN_W - 390, BTN_Y, 100, BTN_H, hwnd, (HMENU)IDC_BACK, hInst, nullptr);
        SendMessageW(g_btnBack, WM_SETFONT, (WPARAM)uiFont, TRUE);

        g_btnInstall = CreateWindowW(L"BUTTON", L"Next >", WS_CHILD | BS_DEFPUSHBUTTON,
            WIN_W - 260, BTN_Y, 120, BTN_H, hwnd, (HMENU)IDC_INSTALL, hInst, nullptr);
        SendMessageW(g_btnInstall, WM_SETFONT, (WPARAM)boldFont, TRUE);

        g_btnCancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | BS_PUSHBUTTON,
            WIN_W - 130, BTN_Y, 100, BTN_H, hwnd, (HMENU)IDC_CANCEL, hInst, nullptr);
        SendMessageW(g_btnCancel, WM_SETFONT, (WPARAM)uiFont, TRUE);

        if (g_alreadyInstalled) {
            g_btnUninstall = CreateWindowW(L"BUTTON", L"Uninstall", WS_CHILD | BS_PUSHBUTTON,
                CONTENT_X, BTN_Y, 110, BTN_H, hwnd, (HMENU)IDC_UNINSTALL, hInst, nullptr);
            SendMessageW(g_btnUninstall, WM_SETFONT, (WPARAM)uiFont, TRUE);
        }

        UpdatePageUI();
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintPage(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetBkColor(hdc, RGB(255, 255, 255));
        SetBkMode(hdc, OPAQUE);
        SetTextColor(hdc, RGB(30, 41, 59));
        return (LRESULT)g_contentBrush;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BROWSE) { OnBrowse(); }
        else if (id == IDC_INSTALL) { OnNext(); }
        else if (id == IDC_BACK) { OnBack(); }
        else if (id == IDC_CANCEL) { OnCancel(); }
        else if (id == IDC_ACCEPT || id == IDC_DECLINE) { UpdatePageUI(); }
        else if (id == IDC_UNINSTALL) {
            if (MessageBoxW(hwnd, (L"Uninstall " + g_info.title + L"?").c_str(), g_appName.c_str(), MB_YESNO | MB_ICONQUESTION) == IDYES) {
                LaunchUninstaller();
            }
        }
        else if (id >= IDC_DOC_BASE && id < IDC_DOC_BASE + 3) {
            int idx = id - IDC_DOC_BASE;
            int doc[3] = { g_readmeDoc, g_changesDoc, g_noticesDoc };
            if (idx >= 0 && idx < 3 && doc[idx] >= 0) {
                RenderDocInto(g_infoView, doc[idx]);
                SetFocus(g_infoView);
            }
        }
        return 0;
    }
    case WM_INSTALL_DONE: {
        SetWindowTextW(g_status, L"Installation complete.");
        SendMessageW(g_progress, PBM_SETPOS, 100, 0);
        for (size_t i = 0; i < g_pages.size(); ++i) {
            if (g_pages[i] == PAGE_FINISHED) { g_pageIndex = (int)i; break; }
        }
        UpdatePageUI();
        return 0;
    }
    case WM_INSTALL_FAIL: {
        SetWindowTextW(g_status, L"Installation failed.");
        std::wstring msg = L"Installation failed:\r\n" + g_lastError;
        MessageBoxW(hwnd, msg.c_str(), g_appName.c_str(), MB_OK | MB_ICONERROR);
        for (size_t i = 0; i < g_pages.size(); ++i) {
            if (g_pages[i] == PAGE_DEST) { g_pageIndex = (int)i; break; }
        }
        UpdatePageUI();
        return 0;
    }
    case WM_DESTROY:
        if (g_contentBrush) { DeleteObject(g_contentBrush); g_contentBrush = nullptr; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    LoadSetupInfo();
    LPWSTR cmd = GetCommandLineW();
    if (wcsstr(cmd, L"/elevcheck")) {
        HANDLE hToken = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
            TOKEN_ELEVATION elev = {};
            DWORD size = 0;
            if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &size)) {
                FILE* f = _wfopen(L"C:\\Users\\Bored\\AppData\\Local\\Temp\\opencode\\elevcheck.txt", L"w");
                if (f) { fwprintf(f, L"IsElevated=%d\n", elev.TokenIsElevated); fclose(f); }
            }
            CloseHandle(hToken);
        }
        return 0;
    }
    if (wcsstr(cmd, L"/install")) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(cmd, &argc);
        std::wstring dest = L"C:\\Users\\Bored\\AppData\\Local\\Temp\\opencode\\unattended_dest";
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], L"/install") == 0 && i + 1 < argc) { dest = argv[i + 1]; break; }
        }
        LocalFree(argv);
        CoInitialize(nullptr);

        InstallJournal journal;
        std::wstring err;
        bool ok = BeginInstall(dest, journal, err);
        if (ok) dest = journal.dest;
        if (ok) ok = ExtractPayload(dest, journal, err);
        if (ok) ok = WriteUninstallerStub(dest, journal, err);
        if (ok) ok = WriteInstallManifest(dest, journal, err);
        if (ok) {
            std::wstring uninstallerPath = dest + L"\\" + UNINSTALLER_NAME;
            if (!RegisterUninstall(dest, uninstallerPath, journal.regKeyCreated)) {
                err = L"Cannot register the installation.";
                ok = false;
            }
        }
        if (!ok) {
            RollbackInstall(journal);
            MessageBoxW(nullptr, (L"Installation failed:\n" + err +
                L"\n\nAny files this attempt created were removed.").c_str(), g_appName.c_str(), MB_OK | MB_ICONERROR);
            CoUninitialize();
            return 1;
        }
        CreateShortcuts(dest);
        MessageBoxW(nullptr, L"Installation completed successfully.", g_appName.c_str(), MB_OK | MB_ICONINFORMATION);
        CoUninitialize();
        return 0;
    }

    ScanPayloadDocs();
    std::wstring regDir;
    if (ReadRegStr(HKEY_LOCAL_MACHINE, REG_KEY, L"InstallLocation", regDir)) {
        g_alreadyInstalled = true;
        g_installedDir = regDir;
    }
    BuildPageSequence();
    g_contentBrush = CreateSolidBrush(RGB(255, 255, 255));

    CoInitialize(nullptr);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(IDI_APPICON));
    wc.hIconSm = LoadIcon(hInst, MAKEINTRESOURCE(IDI_APPICON));
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ZanpharSuiteInstallerWnd";
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, WIN_W, WIN_H };
    AdjustWindowRectEx(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, g_appName.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        0, 0, wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, hInst, nullptr);
    CenterWindow(hwnd);
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return (int)msg.wParam;
}
