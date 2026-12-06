/*
 * Zanphar's Setup -- standalone uninstaller stub.
 *
 * The installer embeds this program as the IDR_UNINSTALLER resource and writes
 * it into the install folder as ZanpharSuiteUninstaller.exe. It carries no
 * payload, no wizard and no documents, so an installation does not need a
 * second copy of the installer on disk just to be removable.
 *
 * Copyright © 1992-2027 Charles McDonald. All rights reserved.
 */

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <algorithm>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "advapi32.lib")

#define IDI_APPICON 201
#define WM_START_UNINSTALL (WM_USER + 20)

static const wchar_t* REG_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZanpharSetup";
static const wchar_t* MANIFEST_NAME = L"ZanpharSuite.files";

static HWND g_hwnd = nullptr;
static HWND g_status = nullptr;
static HWND g_progress = nullptr;
static std::wstring g_displayName = L"Zanphar's Suite";
static std::wstring g_installDir;

static std::wstring GetModulePath() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

static std::wstring GetModuleDir() {
    std::wstring p = GetModulePath();
    size_t pos = p.find_last_of(L"\\/");
    if (pos != std::wstring::npos) p = p.substr(0, pos);
    return p;
}

static bool ReadRegStr(const wchar_t* name, std::wstring& out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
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

static void CenterWindow(HWND hwnd) {
    RECT rc; GetWindowRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

static void RemoveDirectoryRecursive(const std::wstring& path) {
    if (path.size() < 3) return;
    std::wstring from = path;
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);
}

static void RemoveShortcuts() {
    wchar_t programs[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, programs))) return;
    RemoveDirectoryRecursive(std::wstring(programs) + L"\\" + g_displayName);
}

static std::vector<std::wstring> ReadManifest(const std::wstring& dir) {
    std::vector<std::wstring> out;
    HANDLE hFile = CreateFileW((dir + L"\\" + MANIFEST_NAME).c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return out;
    DWORD size = GetFileSize(hFile, nullptr);
    if (size == 0 || size > 4 * 1024 * 1024) { CloseHandle(hFile); return out; }
    std::string bytes(size, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(hFile, &bytes[0], size, &read, nullptr);
    CloseHandle(hFile);
    if (!ok) return out;
    bytes.resize(read);

    int n = MultiByteToWideChar(CP_UTF8, 0, bytes.c_str(), (int)bytes.size(), nullptr, 0);
    std::wstring wide(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, bytes.c_str(), (int)bytes.size(), &wide[0], n);

    std::wstring line;
    for (wchar_t c : wide) {
        if (c == L'\n') {
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            if (!line.empty()) out.push_back(line);
            line.clear();
        } else {
            line += c;
        }
    }
    if (!line.empty()) out.push_back(line);
    return out;
}

// A plain relative path that cannot climb out of the install folder.
static bool SafeRelativePath(const std::wstring& rel) {
    if (rel.empty()) return false;
    if (rel[0] == L'\\' || rel[0] == L'/') return false;
    if (rel.size() > 1 && rel[1] == L':') return false;
    size_t start = 0;
    for (;;) {
        size_t sep = rel.find_first_of(L"\\/", start);
        std::wstring part = rel.substr(start, sep == std::wstring::npos ? std::wstring::npos : sep - start);
        if (part == L"..") return false;
        if (sep == std::wstring::npos) break;
        start = sep + 1;
    }
    return true;
}

// Delete exactly the files the installer recorded, then the folders that leaves
// empty. Anything else in the folder is left alone, so a wrong InstallLocation
// cannot destroy unrelated files. Returns false when there is no record at all.
static bool RemoveInstalledFiles(const std::wstring& dir) {
    std::vector<std::wstring> files = ReadManifest(dir);
    if (files.empty()) return false;

    std::vector<std::wstring> dirs;
    for (const std::wstring& rel : files) {
        if (!SafeRelativePath(rel)) continue;
        std::wstring full = dir + L"\\" + rel;
        for (auto& c : full) if (c == L'/') c = L'\\';
        DeleteFileW(full.c_str());

        size_t slash = full.find_last_of(L'\\');
        while (slash != std::wstring::npos && slash > dir.size()) {
            std::wstring parent = full.substr(0, slash);
            bool known = false;
            for (const std::wstring& d : dirs) {
                if (_wcsicmp(d.c_str(), parent.c_str()) == 0) { known = true; break; }
            }
            if (!known) dirs.push_back(parent);
            slash = parent.find_last_of(L'\\');
        }
    }

    // Deepest first: a parent only goes away once its children are empty.
    std::sort(dirs.begin(), dirs.end(), [](const std::wstring& a, const std::wstring& b) {
        return a.size() > b.size();
    });
    for (const std::wstring& d : dirs) RemoveDirectoryW(d.c_str());
    RemoveDirectoryW(dir.c_str());
    return true;
}

static LRESULT CALLBACK UninstallWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        HINSTANCE hInst = ((CREATESTRUCT*)lParam)->hInstance;
        HICON hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);

        HFONT titleFont = CreateFontW(18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HFONT uiFont = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        std::wstring title = L"Uninstall " + g_displayName;
        HWND hTitle = CreateWindowW(L"STATIC", title.c_str(), WS_CHILD | WS_VISIBLE,
            24, 20, 400, 26, hwnd, nullptr, hInst, nullptr);
        SendMessageW(hTitle, WM_SETFONT, (WPARAM)titleFont, TRUE);

        g_status = CreateWindowW(L"STATIC", L"Preparing...", WS_CHILD | WS_VISIBLE,
            24, 56, 400, 20, hwnd, nullptr, hInst, nullptr);
        SendMessageW(g_status, WM_SETFONT, (WPARAM)uiFont, TRUE);

        g_progress = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | PBS_MARQUEE,
            24, 84, 400, 16, hwnd, nullptr, hInst, nullptr);
        SendMessageW(g_progress, PBM_SETMARQUEE, TRUE, 30);
        PostMessageW(hwnd, WM_START_UNINSTALL, 0, 0);
        return 0;
    }
    case WM_START_UNINSTALL: {
        SetWindowTextW(g_status, L"Removing shortcuts...");
        UpdateWindow(hwnd);
        RemoveShortcuts();

        SetWindowTextW(g_status, L"Removing registry entries...");
        UpdateWindow(hwnd);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, REG_KEY);

        SetWindowTextW(g_status, L"Removing files...");
        UpdateWindow(hwnd);
        std::wstring installDir = g_installDir.empty() ? GetModuleDir() : g_installDir;
        bool filesRemoved = RemoveInstalledFiles(installDir);

        SetWindowTextW(g_status, L"Finalizing...");
        UpdateWindow(hwnd);
        // This exe sits in the folder that was just removed, so it can only go
        // away at the next reboot.
        MoveFileExW(GetModulePath().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);

        SendMessageW(g_progress, PBM_SETMARQUEE, FALSE, 0);
        SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        SendMessageW(g_progress, PBM_SETPOS, 100, 0);
        if (filesRemoved) {
            SetWindowTextW(g_status, L"Uninstallation complete.");
            UpdateWindow(hwnd);
            MessageBoxW(hwnd, (g_displayName + L" has been uninstalled successfully.").c_str(), g_displayName.c_str(), MB_OK | MB_ICONINFORMATION);
        } else {
            SetWindowTextW(g_status, L"Uninstallation complete (files left in place).");
            UpdateWindow(hwnd);
            MessageBoxW(hwnd, (L"No record of what was installed in\n" + installDir +
                L"\nwas found, so its files were left in place.\n\nShortcuts and the Programs and Features entry were removed.").c_str(),
                g_displayName.c_str(), MB_OK | MB_ICONWARNING);
        }
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_CLOSE:
        return 0; // Uninstalling; let the worker finish rather than abandon it.
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    CoInitialize(nullptr);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    ReadRegStr(L"DisplayName", g_displayName);
    if (!ReadRegStr(L"InstallLocation", g_installDir) || g_installDir.empty()) g_installDir = GetModuleDir();

    if (MessageBoxW(nullptr, (L"Are you sure you want to remove " + g_displayName + L"?").c_str(),
            g_displayName.c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES) {
        CoUninitialize();
        return 0;
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = UninstallWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(IDI_APPICON));
    wc.hIconSm = LoadIcon(hInst, MAKEINTRESOURCE(IDI_APPICON));
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ZanpharSuiteUninstallWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, g_displayName.c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0, 460, 150, nullptr, nullptr, hInst, nullptr);
    CenterWindow(hwnd);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
