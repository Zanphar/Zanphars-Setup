// Checks the uninstaller's file removal: the most destructive code in the
// project, and the one place a mistake deletes something the user cares about.
//
// Run it through check_uninstaller.py. Every case builds its own folder under
// %TEMP%, calls the real RemoveInstalledFiles from uninstaller.cpp, and asserts
// what survived. Nothing outside that temp folder is touched.

#define wWinMain zsp_uninstaller_wWinMain
#include "uninstaller.cpp"
#undef wWinMain

#include <cstdio>

static int g_failures = 0;

static void Check(bool ok, const char* what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static std::string Utf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static void MakeFile(const std::wstring& path, const std::string& content) {
    size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos) SHCreateDirectoryExW(nullptr, path.substr(0, slash).c_str(), nullptr);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        printf("  (cannot create %ls)\n", path.c_str());
        return;
    }
    DWORD written = 0;
    if (!content.empty()) WriteFile(h, content.data(), (DWORD)content.size(), &written, nullptr);
    CloseHandle(h);
}

static void WriteManifest(const std::wstring& dir, const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) {
        text += line;
        text += '\n';
    }
    MakeFile(dir + L"\\ZanpharSuite.files", text);
}

static bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

int main() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring root = std::wstring(tmp) + L"zsp_uninst_check";
    RemoveDirectoryRecursive(root);

    // ---- a normal install: everything listed goes, empty folders too ----
    printf("normal install\n");
    std::wstring normal = root + L"\\normal";
    WriteManifest(normal, { "ZanpharSuiteUninstaller.exe", "ZanpharSuite.files", "README.MD",
                            "ZanTV\\zantv-gui.exe", "ZanTV\\data\\list.m3u" });
    MakeFile(normal + L"\\ZanpharSuiteUninstaller.exe", "stub");
    MakeFile(normal + L"\\README.MD", "doc");
    MakeFile(normal + L"\\ZanTV\\zantv-gui.exe", "exe");
    MakeFile(normal + L"\\ZanTV\\data\\list.m3u", "data");
    Check(RemoveInstalledFiles(normal), "the manifest is found and processed");
    Check(!Exists(normal + L"\\README.MD"), "a listed file is removed");
    Check(!Exists(normal + L"\\ZanTV\\data\\list.m3u"), "a listed file in a subfolder is removed");
    Check(!Exists(normal + L"\\ZanTV\\data"), "the emptied subfolder is removed");
    Check(!Exists(normal), "the emptied install folder is removed");

    // ---- a user file at the root must survive and keep the folder alive ----
    printf("planted user file\n");
    std::wstring planted = root + L"\\planted";
    WriteManifest(planted, { "ZanpharSuiteUninstaller.exe", "ZanpharSuite.files", "README.MD",
                             "ZanTV\\zantv-gui.exe" });
    MakeFile(planted + L"\\ZanpharSuiteUninstaller.exe", "stub");
    MakeFile(planted + L"\\README.MD", "doc");
    MakeFile(planted + L"\\ZanTV\\zantv-gui.exe", "exe");
    MakeFile(planted + L"\\my-notes.txt", "not installed by setup");
    Check(RemoveInstalledFiles(planted), "the manifest is found and processed");
    Check(!Exists(planted + L"\\README.MD"), "the installed files are removed");
    Check(!Exists(planted + L"\\ZanTV"), "the app folder is removed");
    Check(Exists(planted + L"\\my-notes.txt"), "the planted user file is kept");
    Check(Exists(planted), "the install folder is kept because it is not empty");

    // ---- a user file inside an app folder keeps that folder ----
    printf("planted file inside an app folder\n");
    std::wstring nested = root + L"\\nested";
    WriteManifest(nested, { "ZanTV\\zantv-gui.exe" });
    MakeFile(nested + L"\\ZanTV\\zantv-gui.exe", "exe");
    MakeFile(nested + L"\\ZanTV\\keep.dat", "user data");
    Check(RemoveInstalledFiles(nested), "the manifest is found and processed");
    Check(!Exists(nested + L"\\ZanTV\\zantv-gui.exe"), "the installed file is removed");
    Check(Exists(nested + L"\\ZanTV\\keep.dat"), "the planted file is kept");
    Check(Exists(nested + L"\\ZanTV"), "the app folder is kept");
    Check(Exists(nested), "the install folder is kept");

    // ---- a manifest that tries to escape the install folder ----
    printf("escaping manifest\n");
    std::wstring escape = root + L"\\escape";
    std::wstring outside = root + L"\\outside.txt";
    MakeFile(outside, "outside the install folder");
    MakeFile(root + L"\\escape_rel.txt", "outside, one level up");
    MakeFile(root + L"\\escape_rel2.txt", "outside, two levels up");
    WriteManifest(escape, { "../escape_rel.txt", "..\\escape_rel2.txt", Utf8(outside), "\\absolute_root.txt" });
    Check(RemoveInstalledFiles(escape), "the manifest is found and processed");
    Check(Exists(root + L"\\escape_rel.txt"), "a ../ entry does not delete outside the folder");
    Check(Exists(root + L"\\escape_rel2.txt"), "a ..\\ entry does not delete outside the folder");
    Check(Exists(outside), "an absolute path entry does not delete outside the folder");
    Check(Exists(escape), "the install folder itself is kept");

    // ---- no manifest at all: nothing may be deleted ----
    printf("missing manifest\n");
    std::wstring missing = root + L"\\missing";
    MakeFile(missing + L"\\thing.txt", "keep me");
    Check(!RemoveInstalledFiles(missing), "a missing manifest is reported as such");
    Check(Exists(missing + L"\\thing.txt"), "nothing is deleted without a manifest");
    Check(Exists(missing), "the install folder is kept");

    // ---- a listed file that is already gone must not abort the rest ----
    printf("partly missing files\n");
    std::wstring partial = root + L"\\partial";
    WriteManifest(partial, { "gone.txt", "present.txt" });
    MakeFile(partial + L"\\present.txt", "here");
    Check(RemoveInstalledFiles(partial), "the manifest is found and processed");
    Check(!Exists(partial + L"\\present.txt"), "the remaining listed file is still removed");

    RemoveDirectoryRecursive(root);

    printf(g_failures ? "\nFAILED: %d check(s)\n" : "\nPASS\n", g_failures);
    return g_failures ? 1 : 0;
}
