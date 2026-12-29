// The launcher: display options, and a check for the music and videos the game would silently do without.
// It runs in the game's own process, before the game's first instruction (see begin() in hooks.cpp).
#include "launcher.h"
#include <algorithm>
#include <atomic>
#include <commctrl.h>
#include <dbt.h>
#include <math.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <stdio.h>

enum { ID_MODE = 100, ID_SIZE, ID_SHAPE, ID_DETAIL, ID_STRETCH, ID_SHOW, ID_PLAY = IDOK, ID_QUIT = IDCANCEL,
       ID_PATCH = 150, ID_CD,
       ID_MEDIA = 200 /* +10 for videos */, M_STATUS = 0, M_PATH, M_FILE, M_FOLDER, M_ADD };
enum { WM_PROGRESS = WM_APP, WM_FINISHED };
static const COLORREF GOOD = RGB(16, 124, 16), BAD = RGB(176, 72, 0), GREY = RGB(96, 96, 96);

static HWND s_wnd, s_bar;
static HFONT s_font, s_big;
static HICON s_logo;
static int s_dpi = 96;
static bool s_play, s_done, s_movies, s_closing, s_pirates;
static std::wstring s_game;
static COLORREF s_color[2], s_checkColor[2]; // music, videos; patch, CD
static HANDLE s_worker;
static std::atomic<bool> s_cancel;
static std::vector<SIZE> s_sizes; // what the size list holds; 0x0 = automatic
static int s_sizeFor = -1;        // display mode the size list was filled for

static int S(int v) { return MulDiv(v, s_dpi, 96); }
static HWND item(int id) { return GetDlgItem(s_wnd, id); }
static HWND add(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id = -1, HFONT font = nullptr) {
    HWND c = CreateWindowExW(!wcscmp(cls, L"EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             S(x), S(y), S(w), S(h), s_wnd, (HMENU)(INT_PTR)id, g_self, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)(font ? font : s_font), TRUE);
    return c;
}
static std::wstring textOf(HWND h) {
    std::wstring s(GetWindowTextLengthW(h) + 1, 0);
    s.resize(GetWindowTextW(h, &s[0], (int)s.size()));
    return s;
}
static int chosen(int id) { return (int)SendMessageW(item(id), CB_GETCURSEL, 0, 0); }
static MONITORINFO monitor() {
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromWindow(s_wnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    return mi;
}

// ---- display options ----
static void fillSizes() {
    int mode = chosen(ID_MODE);
    MONITORINFO mi = monitor();
    int mw = mi.rcMonitor.right - mi.rcMonitor.left, mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
    HWND c = item(ID_SIZE);
    wchar_t t[80];
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    s_sizes.assign(1, SIZE{ 0, 0 });
    EnableWindow(c, mode == DM_WINDOWED);
    if (mode != DM_WINDOWED) {
        swprintf_s(t, L"Match this screen (%d x %d)", mw, mh);
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t);
        SendMessageW(c, CB_SETCURSEL, 0, 0);
        s_sizeFor = mode;
        return;
    }
    swprintf_s(t, L"Fit this screen (%d x %d)", mw * 2 / 3, mh * 2 / 3);
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t);
    static const SIZE common[] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1280, 960 }, { 1366, 768 }, { 1600, 900 },
                                   { 1600, 1200 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1080 }, { 2560, 1440 }, { 2560, 1600 }, { 3440, 1440 }, { 3840, 1600 }, { 3840, 2160 } };
    int pick = 0;
    bool listed = !cfg.windowW;
    auto put = [&](SIZE z, const wchar_t* note) {
        swprintf_s(t, L"%ld x %ld%s", z.cx, z.cy, note);
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t);
        if (z.cx == cfg.windowW && z.cy == cfg.windowH) { pick = (int)s_sizes.size(); listed = true; }
        s_sizes.push_back(z);
    };
    RECT frame = { 0, 0, 0, 0 };
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
    for (auto z : common) if (z.cx + fw <= mi.rcWork.right - mi.rcWork.left && z.cy + fh <= mi.rcWork.bottom - mi.rcWork.top) put(z, L"");
    if (!listed) put({ cfg.windowW, cfg.windowH }, L" (last used)");
    SendMessageW(c, CB_SETCURSEL, pick, 0);
    s_sizeFor = mode;
}
static void setText(const wchar_t* key, const wchar_t* value) {
    if (!WritePrivateProfileStringW(L"mw3wrap", key, value, (s_game + L"mw3wrap.ini").c_str())) LOG_ONCE("launcher: cannot save the settings");
}
static void setNumber(const wchar_t* key, int v) { setText(key, std::to_wstring(v).c_str()); }
static void saveSettings() {
    static const wchar_t* modes[] = { L"borderless", L"fullscreen", L"windowed" };
    cfg.displayMode = chosen(ID_MODE);
    setText(L"DisplayMode", modes[cfg.displayMode]);
    if (cfg.displayMode == DM_WINDOWED) {
        SIZE z = s_sizes[chosen(ID_SIZE)];
        if (z.cx != cfg.windowW || z.cy != cfg.windowH) { // a new size: centre it instead of using the old place
            cfg.windowW = z.cx; cfg.windowH = z.cy;
            g_windowRect = {};
            setText(L"WindowRect", nullptr);
            wchar_t t[32];
            swprintf_s(t, L"%ldx%ld", z.cx, z.cy);
            setText(L"WindowSize", z.cx ? t : L"auto");
        }
    }
    int shape = chosen(ID_SHAPE); // 1 = 4:3
    cfg.widescreen = shape != 1;
    setNumber(L"Widescreen", cfg.widescreen);
    if (shape != 1) { cfg.shape = kShapes[shape].value; setText(L"MissionShape", kShapes[shape].name); }
    int detail = chosen(ID_DETAIL);
    if (detail < 5) { cfg.renderScale = detail; setNumber(L"RenderScale", detail); } // the sixth: a value from the file
    cfg.stretch = IsDlgButtonChecked(s_wnd, ID_STRETCH) == BST_CHECKED;
    setNumber(L"Stretch", cfg.stretch);
    cfg.launcher = IsDlgButtonChecked(s_wnd, ID_SHOW) == BST_CHECKED;
    setNumber(L"Launcher", cfg.launcher);
}

// ---- the game: is it patched, and will it find its CD? These only inform. ----
static void setCheck(int id, bool good, const std::wstring& text) {
    s_checkColor[id - ID_PATCH] = good ? GOOD : BAD;
    SetWindowTextW(item(id), ((good ? L"\x2714  " : L"\x26A0  ") + text).c_str());
    InvalidateRect(item(id), nullptr, TRUE);
}
static bool gameVersion(int* major, int* minor, bool* pirates) { // from the details of Mech3.exe
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    DWORD none, n = GetFileVersionInfoSizeW(exe, &none);
    std::vector<BYTE> b(n);
    VS_FIXEDFILEINFO* f = nullptr;
    UINT len = 0;
    if (!n || !GetFileVersionInfoW(exe, 0, n, b.data())) return false;
    WORD* lang = nullptr;
    if (VerQueryValueW(b.data(), L"\\VarFileInfo\\Translation", (void**)&lang, &len) && len >= 4) {
        wchar_t key[64], *name = nullptr;
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", lang[0], lang[1]);
        if (VerQueryValueW(b.data(), key, (void**)&name, &len) && len) *pirates = wcsstr(name, L"Pirate") != nullptr;
    }
    if (!VerQueryValueW(b.data(), L"\\", (void**)&f, &len) || len < sizeof *f) return false;
    *major = HIWORD(f->dwFileVersionMS); *minor = LOWORD(f->dwFileVersionMS);
    return true;
}
static void refreshCd() {
    wchar_t drive = findGameCd(s_pirates);
    if (drive) setCheck(ID_CD, true, std::wstring(L"Game CD found in drive ") + drive + L":");
    else if (!gameAsksForCd()) setCheck(ID_CD, true, L"Game CD not needed.");
    else setCheck(ID_CD, false, L"No game CD. Insert or mount it.");
}
static void refreshPatch(bool known, int major, int minor) {
    if (!known) setCheck(ID_PATCH, false, L"Unknown version. Needs patch 1.2.");
    else {
        std::wstring v = L"Version " + std::to_wstring(major) + L"." + std::to_wstring(minor);
        bool good = major == 1 && minor == 2;
        setCheck(ID_PATCH, good, good ? L"Patch 1.2 installed." : v + L". Install patch 1.2.");
    }
}

// ---- music and videos ----
static void setStatus(int which, bool good, const std::wstring& text) {
    s_color[which] = good ? GOOD : BAD;
    SetWindowTextW(item(ID_MEDIA + which * 10 + M_STATUS), ((good ? L"\x2714  " : L"\x26A0  ") + text).c_str());
    InvalidateRect(item(ID_MEDIA + which * 10 + M_STATUS), nullptr, TRUE);
}
static void refreshMedia() { // also suggests a source for what is missing
    MediaState s = mediaState(s_game);
    bool menu = false, mission = false;
    for (int t : s.tracks) { menu |= t == 2; mission |= t == 3; }
    bool musicOk = menu && mission, videoOk = s.intro || !s_movies;
    std::wstring from[2];
    if (!musicOk || !videoOk) findMedia(s_game, musicOk ? nullptr : &from[0], videoOk ? nullptr : &from[1]);
    // The source of one is often the source of the other: a disc image holds both.
    std::wstring path[2];
    for (int i = 0; i < (s_movies ? 2 : 1); i++) path[i] = textOf(item(ID_MEDIA + i * 10 + M_PATH));
    if (!musicOk && from[0].empty() && s_movies && hasMusic(path[1])) from[0] = path[1];
    if (!videoOk && from[1].empty() && hasVideos(path[0])) from[1] = path[0];

    const wchar_t* foundIt = L" Found some below: press Add.";
    if (musicOk) setStatus(0, true, L"Menu and mission music found.");
    else {
        std::wstring t = !menu && !mission ? L"No music files. The game needs its CD, or stays silent." : menu ? L"Mission music (track 3) is missing." : L"Menu music (track 2) is missing.";
        setStatus(0, false, from[0].empty() ? t : (!menu && !mission ? L"No music files yet." : t) + foundIt);
    }
    if (s_movies) {
        if (videoOk) setStatus(1, true, std::to_wstring(s.videos) + (s.videos == 1 ? L" video found." : L" videos found."));
        else setStatus(1, false, from[1].empty() ? L"No videos. The intro and mission briefings are skipped without the CD." : std::wstring(L"No videos yet.") + foundIt);
    }
    for (int i = 0; i < (s_movies ? 2 : 1); i++) {
        if (!from[i].empty()) SetWindowTextW(item(ID_MEDIA + i * 10 + M_PATH), from[i].c_str());
        else if (i ? videoOk : musicOk) SetWindowTextW(item(ID_MEDIA + i * 10 + M_PATH), L"");
    }
}
static void browse(int which, bool folder) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    if (!folder) {
        static const COMDLG_FILTERSPEC music[] = { { L"Disc images and music", L"*.cue;*.bin;*.wav;*.flac;*.mp3;*.m4a;*.wma;*.ogg" }, { L"All files", L"*.*" } };
        static const COMDLG_FILTERSPEC video[] = { { L"Disc images", L"*.iso;*.cue;*.bin;*.img" }, { L"All files", L"*.*" } };
        d->SetFileTypes(2, which ? video : music);
    }
    d->SetTitle(which ? (folder ? L"Choose the folder with the videos" : L"Choose a MechWarrior 3 disc image")
                      : (folder ? L"Choose the folder with the music" : L"Choose a disc image (.cue) or a music file"));
    IShellItem* r = nullptr;
    PWSTR p = nullptr;
    if (SUCCEEDED(d->Show(s_wnd)) && SUCCEEDED(d->GetResult(&r)) && SUCCEEDED(r->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
        SetWindowTextW(item(ID_MEDIA + which * 10 + M_PATH), p);
        CoTaskMemFree(p);
    }
    if (r) r->Release();
    d->Release();
}
struct Job { int which; std::wstring from, message; bool ok; };
static DWORD WINAPI importThread(LPVOID p) {
    Job* j = (Job*)p;
    int last = -1;
    j->ok = importMedia(j->which == 0, j->from, s_game, [&](int percent) {
        if (percent != last) PostMessageW(s_wnd, WM_PROGRESS, last = percent, 0);
        return !s_cancel;
    }, &j->message);
    PostMessageW(s_wnd, WM_FINISHED, 0, (LPARAM)j);
    return 0;
}
static void enableAll(bool on) {
    for (HWND c = GetWindow(s_wnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        int id = GetDlgCtrlID(c);
        if (id == ID_QUIT || id < 0) continue;
        EnableWindow(c, on && (id != ID_SIZE || chosen(ID_MODE) == DM_WINDOWED));
    }
    ShowWindow(s_bar, on ? SW_HIDE : SW_SHOW);
}
static void startImport(int which) {
    std::wstring from = textOf(item(ID_MEDIA + which * 10 + M_PATH));
    if (from.empty()) { MessageBoxW(s_wnd, L"First choose where the files are, with File... or Folder...", L"Launcher", MB_ICONINFORMATION); return; }
    s_cancel = false;
    enableAll(false);
    SendMessageW(s_bar, PBM_SETPOS, 0, 0);
    SetWindowTextW(item(ID_QUIT), L"Cancel");
    s_worker = CreateThread(nullptr, 0, importThread, new Job{ which, from }, 0, nullptr);
}
static void finished(Job* j) {
    WaitForSingleObject(s_worker, INFINITE);
    CloseHandle(s_worker);
    s_worker = nullptr;
    enableAll(true);
    SetWindowTextW(item(ID_QUIT), L"Quit");
    std::string plain; // for the log
    for (wchar_t c : j->message) plain += c == L'\n' ? ' ' : c < 127 ? char(c) : '?';
    wlog("launcher: %s: %s", j->which ? "videos" : "music", plain.c_str());
    refreshMedia();
    if (s_closing) { DestroyWindow(s_wnd); delete j; return; }
    if (!s_cancel) MessageBoxW(s_wnd, j->message.c_str(), j->which ? L"Videos" : L"Music", j->ok ? MB_ICONINFORMATION : MB_ICONWARNING);
    delete j;
}

// ---- window ----
static int build() { // returns the height
    const int X = 20, W = 560, L = 150, T = X + 60; // T: the title, beside the logo
    wchar_t t[160];
    SendMessageW(add(L"STATIC", L"", SS_ICON | SS_REALSIZEIMAGE, X, 18, 48, 48), STM_SETICON, (WPARAM)s_logo, 0);
    add(L"STATIC", gameName() ? gameName() : L"MechWarrior 3", SS_NOPREFIX, T, 14, W + X - T, 32, -1, s_big);
    add(L"STATIC", gameName() ? L"Windows 11 wrapper. These settings are saved for next time." : L"This version of the game is not known to the wrapper, so widescreen is not available.", SS_NOPREFIX, T, 48, W + X - T, 20);

    int y = 80;
    add(L"BUTTON", L"Display", BS_GROUPBOX, X, y, W, 192);
    auto row = [&](const wchar_t* label, int id) {
        add(L"STATIC", label, SS_NOPREFIX, X + 14, y + 3, L - 20, 20);
        HWND c = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, X + L, y, W - L - 14, 400, id);
        y += 32;
        return c;
    };
    y += 24;
    HWND c = row(L"Show the game in", ID_MODE);
    for (auto s : { L"Borderless fullscreen (recommended)", L"Fullscreen", L"A window" }) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(c, CB_SETCURSEL, cfg.displayMode, 0);
    row(L"Size", ID_SIZE);
    c = row(L"Mission picture", ID_SHAPE);
    int pick = 0;
    for (int i = 0; i < kShapeCount; i++) {
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)kShapes[i].label);
        if (i != 1 && fabs(kShapes[i].value - cfg.shape) < 0.01) pick = i;
    }
    SendMessageW(c, CB_SETCURSEL, cfg.widescreen ? pick : 1, 0);
    c = row(L"3D detail", ID_DETAIL);
    for (auto s : { L"Automatic (recommended)", L"Original 1999 resolution", L"2x original", L"3x original", L"4x original" }) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s);
    if (cfg.renderScale > 4) { swprintf_s(t, L"%dx original", cfg.renderScale); SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t); }
    SendMessageW(c, CB_SETCURSEL, cfg.renderScale > 4 ? 5 : cfg.renderScale < 0 ? 0 : cfg.renderScale, 0);
    add(L"BUTTON", L"Stretch the 4:3 menus and videos to fill the screen", BS_AUTOCHECKBOX | WS_TABSTOP, X + L, y, W - L - 14, 22, ID_STRETCH);
    CheckDlgButton(s_wnd, ID_STRETCH, cfg.stretch ? BST_CHECKED : BST_UNCHECKED);
    y += 48;

    add(L"BUTTON", L"Game", BS_GROUPBOX, X, y, W, 52);
    int half = (W - 28) / 2, cdX = X + 14;
    if (!s_pirates) { add(L"STATIC", L"", SS_NOPREFIX, X + 14, y + 24, half, 20, ID_PATCH); cdX += half; }
    add(L"STATIC", L"", SS_NOPREFIX, cdX, y + 24, half, 20, ID_CD);
    y += 64;

    for (int i = 0; i < (s_movies ? 2 : 1); i++) {
        int id = ID_MEDIA + i * 10;
        add(L"BUTTON", i ? L"Videos" : L"Music", BS_GROUPBOX, X, y, W, 88);
        add(L"STATIC", L"", SS_NOPREFIX, X + 14, y + 24, W - 28, 20, id + M_STATUS);
        add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, X + 14, y + 50, W - 28 - 246, 26, id + M_PATH);
        SendMessageW(item(id + M_PATH), EM_SETCUEBANNER, TRUE, (LPARAM)(i ? L"VIDEO folder, .iso or .cue" : L"Music folder or .cue"));
        add(L"BUTTON", L"File...", WS_TABSTOP, X + W - 14 - 238, y + 49, 74, 28, id + M_FILE);
        add(L"BUTTON", L"Folder...", WS_TABSTOP, X + W - 14 - 156, y + 49, 74, 28, id + M_FOLDER);
        add(L"BUTTON", L"Add", WS_TABSTOP, X + W - 14 - 74, y + 49, 74, 28, id + M_ADD);
        y += 100;
    }
    add(L"BUTTON", L"Show this window every time", BS_AUTOCHECKBOX | WS_TABSTOP, X, y + 6, 330, 22, ID_SHOW);
    CheckDlgButton(s_wnd, ID_SHOW, cfg.launcher ? BST_CHECKED : BST_UNCHECKED);
    s_color[0] = s_color[1] = GREY;
    add(L"STATIC", L"If off, hold Shift while starting the game to see it.", SS_NOPREFIX, X, y + 30, 330, 20);
    add(L"BUTTON", L"Quit", WS_TABSTOP, X + W - 210, y + 10, 98, 34, ID_QUIT);
    add(L"BUTTON", L"Play", BS_DEFPUSHBUTTON | WS_TABSTOP, X + W - 104, y + 10, 104, 34, ID_PLAY);
    s_bar = add(PROGRESS_CLASSW, L"", 0, X, y + 54, W, 8);
    ShowWindow(s_bar, SW_HIDE);
    return y + 72;
}
static void close() {
    if (s_worker) { s_cancel = true; s_closing = true; return; }
    DestroyWindow(s_wnd);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CTLCOLORSTATIC: {
        int id = GetDlgCtrlID((HWND)l);
        SetBkColor((HDC)w, GetSysColor(COLOR_WINDOW));
        SetTextColor((HDC)w, id == ID_PATCH || id == ID_CD ? s_checkColor[id - ID_PATCH] : id == ID_MEDIA ? s_color[0] : id == ID_MEDIA + 10 ? s_color[1] : GetSysColor(COLOR_WINDOWTEXT));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_COMMAND: {
        int id = LOWORD(w), note = HIWORD(w);
        if (id == ID_MODE && note == CBN_SELCHANGE) fillSizes();
        else if (id == ID_PLAY && note == BN_CLICKED && !s_worker) { saveSettings(); g_monitor = MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY); s_play = true; DestroyWindow(h); }
        else if (id == ID_QUIT && note == BN_CLICKED) { if (s_worker) s_cancel = true; else DestroyWindow(h); }
        else if (id >= ID_MEDIA && note == BN_CLICKED && !s_worker) {
            int which = (id - ID_MEDIA) / 10, what = (id - ID_MEDIA) % 10;
            if (what == M_FILE || what == M_FOLDER) browse(which, what == M_FOLDER);
            else if (what == M_ADD) startImport(which);
        }
        return 0;
    }
    case WM_EXITSIZEMOVE: { // maybe on another screen now
        LRESULT keep = chosen(ID_SIZE);
        if (s_sizeFor >= 0) { fillSizes(); if (keep > 0 && keep < (LRESULT)s_sizes.size()) SendMessageW(item(ID_SIZE), CB_SETCURSEL, keep, 0); }
        return 0;
    }
    case WM_PROGRESS: SendMessageW(s_bar, PBM_SETPOS, w, 0); return 0;
    case WM_FINISHED: finished((Job*)l); return 0;
    case WM_DEVICECHANGE: // a disc was inserted, mounted or taken out
        if ((w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) && l && ((DEV_BROADCAST_HDR*)l)->dbch_devicetype == DBT_DEVTYP_VOLUME) refreshCd();
        return TRUE;
    case WM_CLOSE: close(); return 0;
    case WM_DESTROY: s_done = true; return 0; // no PostQuitMessage: the game has yet to use this thread's messages
    }
    return DefWindowProcW(h, m, w, l);
}

bool showLauncher() {
    // Modern controls: the DLL carries its own manifest for them, because the game has none.
    ACTCTXW a = { sizeof a };
    a.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
    a.hModule = g_self; a.lpResourceName = MAKEINTRESOURCEW(2);
    HANDLE ctx = CreateActCtxW(&a);
    ULONG_PTR cookie = 0;
    bool active = ctx != INVALID_HANDLE_VALUE && ActivateActCtx(ctx, &cookie);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&icc);

    wchar_t dir[MAX_PATH] = L"";
    GetModuleFileNameW(g_self, dir, MAX_PATH);
    if (wchar_t* p = wcsrchr(dir, L'\\')) p[1] = 0;
    s_game = dir;
    int major = 0, minor = 0;
    bool known = gameVersion(&major, &minor, &s_pirates);
    if (gameName()) s_pirates = !gameHasMovies();
    s_movies = !s_pirates;
    HDC dc = GetDC(nullptr);
    s_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    s_font = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    s_big = CreateFontW(-S(22), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = proc; wc.hInstance = g_self; wc.lpszClassName = L"MW3WrapLauncher";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    auto icon = [](int size) { return (HICON)LoadImageW(g_self, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0); };
    wc.hIcon = icon(GetSystemMetrics(SM_CXICON)); wc.hIconSm = icon(GetSystemMetrics(SM_CXSMICON));
    s_logo = icon(S(48));
    RegisterClassExW(&wc);
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    s_wnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, (std::wstring(gameName() ? gameName() : L"MechWarrior 3") + L" launcher").c_str(), style,
                            CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, g_self, nullptr);
    if (s_wnd) {
        int height = build();
        fillSizes();
        if (!s_pirates) refreshPatch(known, major, minor);
        refreshCd();
        refreshMedia();
        RECT r = { 0, 0, S(600), S(height) };
        AdjustWindowRect(&r, style, FALSE);
        POINT cursor;
        GetCursorPos(&cursor); // the screen the player is using
        MONITORINFO mi = { sizeof mi };
        GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &mi);
        int w = r.right - r.left, h = r.bottom - r.top;
        SetWindowPos(s_wnd, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2, std::max(mi.rcWork.top, (mi.rcWork.top + mi.rcWork.bottom - h) / 2), w, h, SWP_NOZORDER);
        fillSizes();
        ShowWindow(s_wnd, SW_SHOWNORMAL);
        SetForegroundWindow(s_wnd);
        SetFocus(item(ID_PLAY));
        MSG msg;
        while (!s_done && GetMessageW(&msg, nullptr, 0, 0) > 0)
            if (!IsDialogMessageW(s_wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    } else s_play = true; // better to play with the saved settings than not at all
    UnregisterClassW(wc.lpszClassName, g_self);
    DeleteObject(s_font); DeleteObject(s_big);
    for (HICON i : { wc.hIcon, wc.hIconSm, s_logo }) if (i) DestroyIcon(i);
    if (SUCCEEDED(com)) CoUninitialize();
    if (active) DeactivateActCtx(0, cookie);
    if (ctx != INVALID_HANDLE_VALUE) ReleaseActCtx(ctx);
    return s_play;
}
