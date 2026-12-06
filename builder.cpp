// Setup.ini Builder: a small form over the seven [Setup] values the installer
// reads (installer.cpp's ApplySetupKey), so the file can be created or changed
// without hand-editing text. It edits the file in place: comments, ordering and
// line endings of an existing Setup.ini are kept, and a missing key is added to
// the [Setup] section. A file with no [Setup] section is written from scratch.
//
// Build: builder.bat

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <string>
#include <vector>

// ---------- text and file helpers ----------

static std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &out[0], n);
    return out;
}

static std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Lines without their end-of-line; \r is dropped so CRLF and LF read the same.
static std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find(L'\n', pos);
        if (nl == std::wstring::npos) nl = text.size();
        std::wstring line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        lines.push_back(line);
        pos = nl + 1;
    }
    return lines;
}

static bool ReadTextFile(const std::wstring& path, std::wstring& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(h, nullptr);
    std::string bytes;
    if (size > 0 && size != INVALID_FILE_SIZE) {
        bytes.resize(size);
        DWORD read = 0;
        if (!ReadFile(h, &bytes[0], size, &read, nullptr)) { CloseHandle(h); return false; }
        bytes.resize(read);
    }
    CloseHandle(h);
    out = Utf8ToWide(bytes);
    if (!out.empty() && out[0] == 0xFEFF) out.erase(0, 1);
    return true;
}

static bool WriteTextFile(const std::wstring& path, const std::wstring& text) {
    std::string bytes = WideToUtf8(text);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = bytes.empty() || (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &written, nullptr) && written == bytes.size());
    CloseHandle(h);
    return ok == TRUE;
}

static std::wstring ExeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p = buf;
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(0, pos);
}

// ---------- the seven values ----------

struct Field {
    const wchar_t* key;
    const wchar_t* label;
    const wchar_t* hint;      // comment written when the file is created
    const wchar_t* fallback;  // installer.cpp's built-in default
    HWND edit;
};

static Field g_fields[] = {
    { L"AppName",      L"Installer name",        L"Title of the installer: window caption and message box titles.",  L"Zanphar's Setup", nullptr },
    { L"ProductName",  L"Product name",          L"The product this installer deploys.",                             L"Zanphar's Suite", nullptr },
    { L"Slogan",       L"Sidebar slogan",        L"Short line shown under the name in the sidebar.",                 L"Installer", nullptr },
    { L"AppVersion",   L"Version",               L"Version shown in the sidebar and in Programs and Features.",      L"1.0.0", nullptr },
    { L"License",      L"Licence",               L"Licence the software is distributed under, shown in the footer.", L"BSD 3-Clause", nullptr },
    { L"AppPublisher", L"Publisher",             L"Publisher recorded in Programs and Features.",                    L"Zanphar", nullptr },
    { L"DefaultDir",   L"Default install folder", L"Folder proposed on the Select Destination Location page.",       L"C:\\Program Files\\Zanphar's Suite", nullptr },
};
static const int kFieldCount = (int)(sizeof(g_fields) / sizeof(g_fields[0]));

// Everything installer.cpp's ApplySetupKey reads, aliases included.
static bool IsKnownKey(const std::wstring& key) {
    static const wchar_t* known[] = {
        L"AppName", L"ProductName", L"Slogan", L"AppVersion", L"Version",
        L"License", L"AppPublisher", L"Publisher", L"DefaultDir"
    };
    for (const wchar_t* k : known) if (key == k) return true;
    return false;
}

static bool IsSetupSection(const std::wstring& trimmedLine) {
    if (trimmedLine.empty() || trimmedLine[0] != L'[') return false;
    size_t close = trimmedLine.find(L']');
    std::wstring name = close == std::wstring::npos ? trimmedLine.substr(1) : trimmedLine.substr(1, close - 1);
    return Trim(name) == L"Setup";
}

// [Setup] keys the installer does not read: a typo there shows a built-in
// default without any warning from the installer itself.
static std::vector<std::wstring> UnknownKeys(const std::wstring& text) {
    std::vector<std::wstring> unknown;
    bool inSetup = true;
    for (const std::wstring& line : SplitLines(text)) {
        std::wstring t = Trim(line);
        if (t.empty() || t[0] == L';' || t[0] == L'#') continue;
        if (t[0] == L'[') { inSetup = IsSetupSection(t); continue; }
        if (!inSetup) continue;
        size_t eq = t.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = Trim(t.substr(0, eq));
        if (!key.empty() && !IsKnownKey(key)) unknown.push_back(key);
    }
    return unknown;
}

// The values already in the text, keyed by canonical name.
static bool ValueOf(const std::wstring& text, const wchar_t* key, std::wstring& out) {
    bool inSetup = true;
    for (const std::wstring& line : SplitLines(text)) {
        std::wstring t = Trim(line);
        if (t.empty() || t[0] == L';' || t[0] == L'#') continue;
        if (t[0] == L'[') { inSetup = IsSetupSection(t); continue; }
        if (!inSetup) continue;
        size_t eq = t.find(L'=');
        if (eq == std::wstring::npos) continue;
        if (Trim(t.substr(0, eq)) != key) continue;
        std::wstring value = Trim(t.substr(eq + 1));
        if (value.empty()) continue;
        out = value;
        return true;
    }
    return false;
}

// Rewrites the [Setup] values, leaving every other line where it is. A missing
// key is added at the end of the section; a file without one is written whole.
static std::wstring ApplyValues(const std::wstring& original, const std::vector<std::pair<std::wstring, std::wstring>>& values) {
    const std::wstring eol = original.find(L"\r\n") != std::wstring::npos ? L"\r\n" : L"\n";
    std::vector<std::wstring> out;
    std::vector<bool> done(values.size(), false);
    bool inSetup = false;
    bool sawSetup = false;

    auto appendMissing = [&]() {
        for (size_t i = 0; i < values.size(); ++i) {
            if (done[i]) continue;
            out.push_back(values[i].first + L"=" + values[i].second);
            done[i] = true;
        }
    };

    for (const std::wstring& line : SplitLines(original)) {
        std::wstring t = Trim(line);
        if (!t.empty() && t[0] == L'[') {
            if (inSetup) appendMissing();
            inSetup = IsSetupSection(t);
            if (inSetup) sawSetup = true;
            out.push_back(line);
            continue;
        }
        if (inSetup && !t.empty() && t[0] != L';' && t[0] != L'#') {
            size_t eq = t.find(L'=');
            if (eq != std::wstring::npos) {
                std::wstring key = Trim(t.substr(0, eq));
                bool replaced = false;
                for (size_t i = 0; i < values.size(); ++i) {
                    if (key != values[i].first) continue;
                    out.push_back(key + L"=" + values[i].second);
                    done[i] = true;
                    replaced = true;
                    break;
                }
                if (replaced) continue;
            }
        }
        out.push_back(line);
    }
    if (inSetup) appendMissing();

    if (!sawSetup) {
        out.clear();
        out.push_back(L"; Setup.ini -- branding and install defaults, written by the Setup.ini Builder.");
        out.push_back(L"; The installer embeds this file; a Setup.ini beside the exe overrides it.");
        out.push_back(L"");
        out.push_back(L"[Setup]");
        for (size_t i = 0; i < values.size(); ++i) {
            out.push_back(std::wstring(L"; ") + g_fields[i].hint);
            out.push_back(values[i].first + L"=" + values[i].second);
        }
    }

    std::wstring text;
    for (size_t i = 0; i < out.size(); ++i) {
        text += out[i];
        text += eol;
    }
    return text;
}

// ---------- window ----------

enum {
    IDC_EDIT_BASE = 1000,
    IDC_BROWSE = 1100,
    IDC_NEW = 1201,
    IDC_OPEN,
    IDC_SAVE,
    IDC_SAVEAS,
    IDC_STATUS = 1300,
    IDC_HINT = 1301,
    WM_APP_READY = WM_APP + 1,
};

static HWND g_hwnd = nullptr;
static HWND g_status = nullptr;
static HWND g_hint = nullptr;
static std::wstring g_path;     // the file being edited, empty until saved
static std::wstring g_original; // its text when loaded, so comments survive

static void SetFieldText(int i, const std::wstring& text) {
    if (i >= 0 && i < kFieldCount && g_fields[i].edit) SetWindowTextW(g_fields[i].edit, text.c_str());
}

static std::wstring GetFieldText(int i) {
    if (i < 0 || i >= kFieldCount || !g_fields[i].edit) return L"";
    wchar_t buf[2048];
    GetWindowTextW(g_fields[i].edit, buf, 2048);
    return Trim(buf);
}

static std::vector<std::pair<std::wstring, std::wstring>> CurrentValues() {
    std::vector<std::pair<std::wstring, std::wstring>> values;
    for (int i = 0; i < kFieldCount; ++i) values.push_back(std::make_pair(std::wstring(g_fields[i].key), GetFieldText(i)));
    return values;
}

static void UpdateCaption() {
    std::wstring caption = L"Setup.ini Builder";
    if (!g_path.empty()) caption += L"  \x2014  " + g_path;
    if (g_hwnd) SetWindowTextW(g_hwnd, caption.c_str());
}

static void ShowStatus(const std::wstring& text) {
    SetWindowTextW(g_status, text.c_str());
}

static void LoadIntoFields(const std::wstring& text) {
    for (int i = 0; i < kFieldCount; ++i) {
        std::wstring value;
        if (!ValueOf(text, g_fields[i].key, value)) value = g_fields[i].fallback;
        SetFieldText(i, value);
    }
    std::vector<std::wstring> unknown = UnknownKeys(text);
    if (!unknown.empty()) {
        std::wstring names;
        for (size_t i = 0; i < unknown.size(); ++i) names += (i ? L", " : L"") + unknown[i];
        SetWindowTextW(g_hint, (L"Not read by the installer: " + names).c_str());
    } else {
        SetWindowTextW(g_hint, L"All keys are ones the installer reads.");
    }
}

static void NewFile() {
    g_path.clear();
    g_original.clear();
    for (int i = 0; i < kFieldCount; ++i) SetFieldText(i, g_fields[i].fallback);
    SetWindowTextW(g_hint, L"Nothing loaded: Save As writes a new Setup.ini.");
    ShowStatus(L"New Setup.ini — fill in the values, then Save As.");
    UpdateCaption();
}

static bool LoadFile(const std::wstring& path, std::wstring& err) {
    std::wstring text;
    if (!ReadTextFile(path, text)) { err = L"Cannot read " + path; return false; }
    g_path = path;
    g_original = text;
    LoadIntoFields(text);
    ShowStatus(L"Loaded " + path + L" (" + std::to_wstring(SplitLines(text).size()) + L" lines)");
    UpdateCaption();
    return true;
}

static bool SaveTo(const std::wstring& path, std::wstring& err) {
    std::vector<std::pair<std::wstring, std::wstring>> values = CurrentValues();
    std::wstring empty;
    for (size_t i = 0; i < values.size(); ++i) {
        if (!values[i].second.empty()) continue;
        if (!empty.empty()) empty += L", ";
        empty += values[i].first;
    }
    if (!empty.empty()) {
        err = L"These values are empty and the installer would ignore them:\n\n" + empty +
              L"\n\nFill them in before saving.";
        return false;
    }

    std::wstring text = ApplyValues(g_original, values);
    if (!WriteTextFile(path, text)) { err = L"Cannot write " + path; return false; }
    g_path = path;
    g_original = text;
    std::vector<std::wstring> unknown = UnknownKeys(text);
    std::wstring status = L"Saved " + path + L" — run reb.bat to embed it.";
    if (!unknown.empty()) {
        std::wstring names;
        for (size_t i = 0; i < unknown.size(); ++i) names += (i ? L", " : L"") + unknown[i];
        status += L"  Keys the installer ignores: " + names + L".";
        SetWindowTextW(g_hint, (L"Not read by the installer: " + names).c_str());
    } else {
        SetWindowTextW(g_hint, L"All keys are ones the installer reads.");
    }
    ShowStatus(status);
    UpdateCaption();
    return true;
}

static bool AskPath(std::wstring& path) {
    wchar_t buf[MAX_PATH] = L"";
    if (!g_path.empty()) {
        wcsncpy(buf, g_path.c_str(), MAX_PATH - 1);
    } else {
        std::wstring dir = ExeDir();
        wcsncpy(buf, (dir + L"\\Setup.ini").c_str(), MAX_PATH - 1);
    }
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Setup.ini\0*.ini\0All files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"ini";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return false;
    path = buf;
    return true;
}

static bool AskOpenPath(std::wstring& path) {
    wchar_t buf[MAX_PATH] = L"";
    std::wstring dir = g_path.empty() ? ExeDir() : g_path;
    wcsncpy(buf, dir.c_str(), MAX_PATH - 1);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Setup.ini\0*.ini\0All files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return false;
    path = buf;
    return true;
}

static void BrowseFolder() {
    BROWSEINFOW bi = {};
    bi.hwndOwner = g_hwnd;
    bi.lpszTitle = L"Choose the folder the installer should propose";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t path[MAX_PATH];
    if (SHGetPathFromIDListW(pidl, path)) SetFieldText(kFieldCount - 1, path);
    CoTaskMemFree(pidl);
}

static void CreateControls(HWND hwnd) {
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    const int labelX = 16, labelW = 172, editX = 194, editW = 330, rowH = 23, step = 31, top = 18;

    for (int i = 0; i < kFieldCount; ++i) {
        int y = top + i * step;
        HWND label = CreateWindowW(L"STATIC", g_fields[i].label, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                   labelX, y + 4, labelW, rowH, hwnd, nullptr, nullptr, nullptr);
        g_fields[i].edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                           editX, y, editW, rowH, hwnd, (HMENU)(INT_PTR)(IDC_EDIT_BASE + i), nullptr, nullptr);
        SendMessageW(label, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(g_fields[i].edit, WM_SETFONT, (WPARAM)font, TRUE);
        if (i == kFieldCount - 1) {
            HWND browse = CreateWindowW(L"BUTTON", L"Browse...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                        editX + editW + 8, y, 78, rowH, hwnd, (HMENU)IDC_BROWSE, nullptr, nullptr);
            SendMessageW(browse, WM_SETFONT, (WPARAM)font, TRUE);
        }
    }

    int buttonsY = top + kFieldCount * step + 12;
    struct { const wchar_t* text; int id; int width; } buttons[] = {
        { L"New", IDC_NEW, 88 }, { L"Open...", IDC_OPEN, 88 }, { L"Save", IDC_SAVE, 88 }, { L"Save As...", IDC_SAVEAS, 100 }
    };
    int x = 620 - 16;
    for (int i = 3; i >= 0; --i) {
        x -= buttons[i].width;
        HWND b = CreateWindowW(L"BUTTON", buttons[i].text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                               x, buttonsY, buttons[i].width, rowH + 3, hwnd, (HMENU)(INT_PTR)buttons[i].id, nullptr, nullptr);
        SendMessageW(b, WM_SETFONT, (WPARAM)font, TRUE);
        x -= 10;
    }

    g_hint = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
                           16, buttonsY + 38, 588, 18, hwnd, (HMENU)IDC_HINT, nullptr, nullptr);
    g_status = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_PATHELLIPSIS,
                             16, buttonsY + 60, 588, 18, hwnd, (HMENU)IDC_STATUS, nullptr, nullptr);
    SendMessageW(g_hint, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)font, TRUE);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        CreateControls(hwnd);
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BROWSE) { BrowseFolder(); return 0; }
        if (id == IDC_NEW) { NewFile(); return 0; }
        if (id == IDC_OPEN) {
            std::wstring path, err;
            if (!AskOpenPath(path)) return 0;
            if (!LoadFile(path, err)) MessageBoxW(hwnd, err.c_str(), L"Setup.ini Builder", MB_OK | MB_ICONERROR);
            return 0;
        }
        if (id == IDC_SAVE || id == IDC_SAVEAS) {
            std::wstring path = g_path, err;
            if (id == IDC_SAVEAS || path.empty()) {
                if (!AskPath(path)) return 0;
            }
            if (!SaveTo(path, err)) MessageBoxW(hwnd, err.c_str(), L"Setup.ini Builder", MB_OK | MB_ICONWARNING);
            return 0;
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    CoInitialize(nullptr);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"SetupIniBuilderWnd";
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(201), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) return 1;

    RECT rc = { 0, 0, 620, 336 };
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Setup.ini Builder",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                x, y, w, h, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;

    std::wstring beside = ExeDir() + L"\\Setup.ini";
    std::wstring err;
    if (!LoadFile(beside, err)) NewFile();

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CoUninitialize();
    return 0;
}
