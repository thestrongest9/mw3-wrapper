// Everything that is not graphics: DLL entry, config, clock, frame limiter, window and input.
#include "common.h"
#define DIRECTINPUT_VERSION 0x0500
#include <dinput.h>
#include <stdio.h>
#include <stdarg.h>

Config cfg;
HMODULE g_self;
char g_dir[MAX_PATH];
WindowState g_win;

// ---- log ----
static FILE* s_log;
static CRITICAL_SECTION s_logCs;
void wlog(const char* fmt, ...) {
    if (!s_log) return;
    EnterCriticalSection(&s_logCs);
    va_list a;
    va_start(a, fmt);
    fprintf(s_log, "[%9.3f] ", nowSeconds());
    vfprintf(s_log, fmt, a);
    fputc('\n', s_log);
    fflush(s_log);
    va_end(a);
    LeaveCriticalSection(&s_logCs);
}

// ---- clock ----
// The game computes dt from GetTickCount()*0.001 kept in a 32-bit float. With the real tick count
// that float runs out of precision as Windows uptime grows (0.125 s steps after ~12 days), and
// the tick itself only moves every ~15.6 ms. Counting real milliseconds from game start fixes both.
static LARGE_INTEGER s_freq, s_start;
double nowSeconds() {
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return double(n.QuadPart - s_start.QuadPart) / double(s_freq.QuadPart);
}
static DWORD WINAPI hkTicks() { return 1000 + DWORD(nowSeconds() * 1000.0); }

void frameLimit() {
    static double next;
    static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    if (cfg.maxFps <= 0) return;
    double period = 1.0 / cfg.maxFps, now = nowSeconds();
    if (next < now - period) next = now; // fell behind: do not try to catch up with a burst
    double wait = next - now;
    if (wait > 0.0015) {
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -LONGLONG((wait - 0.001) * 1e7);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
        } else Sleep(DWORD((wait - 0.001) * 1000));
    }
    while (nowSeconds() < next) YieldProcessor();
    next += period;
}

// ---- window ----
static WNDPROC s_oldProc;
static bool s_wide; // window is unicode

void computeView() {
    int cw = g_win.clientW, ch = g_win.clientH;
    if (cfg.stretch) { g_win.view = { 0, 0, cw, ch }; return; }
    int w = cw, h = cw * 3 / 4; // every mode the game offers was shown on a 4:3 monitor
    if (h > ch) { h = ch; w = ch * 4 / 3; }
    g_win.view = { (cw - w) / 2, (ch - h) / 2, (cw - w) / 2 + w, (ch - h) / 2 + h };
}
static POINT toLogical(POINT p) {
    const RECT& v = g_win.view;
    int vw = v.right - v.left, vh = v.bottom - v.top;
    if (vw <= 0 || vh <= 0) return p;
    LONG x = MulDiv(p.x - v.left, g_win.logicalW, vw), y = MulDiv(p.y - v.top, g_win.logicalH, vh);
    x = x < 0 ? 0 : x >= g_win.logicalW ? g_win.logicalW - 1 : x;
    y = y < 0 ? 0 : y >= g_win.logicalH ? g_win.logicalH - 1 : y;
    return { x, y };
}
static POINT toClient(POINT p) {
    const RECT& v = g_win.view;
    return { v.left + MulDiv(p.x, v.right - v.left, g_win.logicalW), v.top + MulDiv(p.y, v.bottom - v.top, g_win.logicalH) };
}
static void confine(bool on) {
    if (!cfg.confineMouse) return;
    if (!on || !g_win.hwnd) { ClipCursor(nullptr); return; }
    RECT r = g_win.view;
    MapWindowPoints(g_win.hwnd, nullptr, (POINT*)&r, 2);
    ClipCursor(&r);
}
static void updateClient() {
    RECT r;
    GetClientRect(g_win.hwnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return; // minimised
    g_win.clientW = r.right; g_win.clientH = r.bottom;
    computeView();
}

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST && m != WM_MOUSEWHEEL) {
        POINT p = toLogical({ (short)LOWORD(l), (short)HIWORD(l) });
        l = MAKELPARAM(p.x, p.y);
    }
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) { updateClient(); l = MAKELPARAM(g_win.logicalW, g_win.logicalH); }
        break;
    case WM_ACTIVATEAPP: confine(w != 0); break;
    case WM_SETFOCUS: confine(true); break;
    case WM_DESTROY:
        confine(false);
        g_win.hwnd = nullptr;
        break;
    case WM_SYSCOMMAND: // no screen saver, no menu mode from a stray Alt press
        if ((w & 0xFFF0) == SC_SCREENSAVE || (w & 0xFFF0) == SC_MONITORPOWER || (w & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    }
    return s_wide ? CallWindowProcW(s_oldProc, h, m, w, l) : CallWindowProcA(s_oldProc, h, m, w, l);
}

static void placeWindow() {
    HWND h = g_win.hwnd;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT r = mi.rcMonitor;
    LONG style = WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    if (cfg.windowed) {
        style = WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        int ch = (mi.rcWork.bottom - mi.rcWork.top) * 3 / 4, cw = ch * 4 / 3;
        RECT c = { 0, 0, cw, ch };
        AdjustWindowRect(&c, style, FALSE);
        int ww = c.right - c.left, wh = c.bottom - c.top;
        r.left = (mi.rcWork.left + mi.rcWork.right - ww) / 2; r.top = (mi.rcWork.top + mi.rcWork.bottom - wh) / 2;
        r.right = r.left + ww; r.bottom = r.top + wh;
    }
    if (GetWindowLongA(h, GWL_STYLE) != style) SetWindowLongA(h, GWL_STYLE, style);
    LONG ex = GetWindowLongA(h, GWL_EXSTYLE) & ~(WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME | WS_EX_TOPMOST);
    SetWindowLongA(h, GWL_EXSTYLE, ex);
    SetWindowPos(h, HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    updateClient();
}

void attachWindow(HWND h) {
    if (!h) return;
    if (g_win.hwnd != h) {
        g_win.hwnd = h;
        s_wide = IsWindowUnicode(h) != 0;
        s_oldProc = (WNDPROC)(s_wide ? SetWindowLongW(h, GWL_WNDPROC, (LONG)wndProc) : SetWindowLongA(h, GWL_WNDPROC, (LONG)wndProc));
        char t[128] = "", c[128] = "";
        GetWindowTextA(h, t, 128); GetClassNameA(h, c, 128);
        wlog("attached to window %p '%s' class '%s'", h, t, c);
    }
}
void setLogicalMode(int w, int h) {
    g_win.logicalW = w; g_win.logicalH = h;
    if (!g_win.hwnd) return;
    placeWindow();
    wlog("mode %dx%d -> client %dx%d, image at %ld,%ld-%ld,%ld", w, h, g_win.clientW, g_win.clientH,
         g_win.view.left, g_win.view.top, g_win.view.right, g_win.view.bottom);
    confine(GetForegroundWindow() == g_win.hwnd);
}

// The game sees a window at 0,0 whose client area is exactly the resolution it asked for.
static BOOL WINAPI hkGetClientRect(HWND h, LPRECT r) {
    if (h && h == g_win.hwnd) { *r = { 0, 0, g_win.logicalW, g_win.logicalH }; return TRUE; }
    return GetClientRect(h, r);
}
static BOOL WINAPI hkClientToScreen(HWND h, LPPOINT p) { return h && h == g_win.hwnd ? TRUE : ClientToScreen(h, p); }
static BOOL WINAPI hkScreenToClient(HWND h, LPPOINT p) { return h && h == g_win.hwnd ? TRUE : ScreenToClient(h, p); }
static BOOL WINAPI hkGetCursorPos(LPPOINT p) {
    if (!GetCursorPos(p)) return FALSE;
    if (g_win.hwnd) { ScreenToClient(g_win.hwnd, p); *p = toLogical(*p); }
    return TRUE;
}
static BOOL WINAPI hkSetCursorPos(int x, int y) {
    if (!g_win.hwnd) return SetCursorPos(x, y);
    if (GetForegroundWindow() != g_win.hwnd) return TRUE; // leave the desktop pointer alone
    POINT p = toClient({ x, y });
    ClientToScreen(g_win.hwnd, &p);
    return SetCursorPos(p.x, p.y);
}
static BOOL WINAPI hkPeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT f) {
    presentIfPending();
    return PeekMessageA(m, h, a, b, f);
}

// Text is drawn by GDI on black and every non-black pixel is copied to the screen, so smoothed
// edges turn into a dark fringe. Ask for the hard-edged glyphs Windows gave the game in 1999.
static HFONT WINAPI hkCreateFontIndirectA(const LOGFONTA* f) {
    if (!f) return nullptr;
    LOGFONTA l = *f;
    l.lfQuality = NONANTIALIASED_QUALITY;
    return CreateFontIndirectA(&l);
}
static HFONT WINAPI hkCreateFontA(int h, int w, int e, int o, int wt, DWORD i, DWORD u, DWORD s, DWORD cs, DWORD op, DWORD cp, DWORD, DWORD pf, LPCSTR face) {
    return CreateFontA(h, w, e, o, wt, i, u, s, cs, op, cp, NONANTIALIASED_QUALITY, pf, face);
}

// ---- DirectInput: the system DLL still works; it just has to survive focus changes ----
typedef HRESULT(WINAPI* PFN_DICreate)(HINSTANCE, DWORD, LPDIRECTINPUTA*, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateDevice)(void*, REFGUID, void**, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetState)(void*, DWORD, LPVOID);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetData)(void*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Acquire)(void*);

struct DevHook { void** vt; PFN_GetState state; PFN_GetData data; };
static DevHook s_dev[16];
static int s_devCount;
static PFN_CreateDevice s_createDevice;
static void** s_diVt;

static bool swapPtr(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}
static DevHook* devOf(void* self) {
    void** vt = *(void***)self;
    for (int i = 0; i < s_devCount; i++) if (s_dev[i].vt == vt) return &s_dev[i];
    return nullptr;
}
static bool reacquire(void* self, HRESULT hr) {
    if (hr != DIERR_INPUTLOST && hr != DIERR_NOTACQUIRED) return false;
    if (!g_win.hwnd || GetForegroundWindow() != g_win.hwnd) return false;
    return SUCCEEDED(((PFN_Acquire)(*(void***)self)[7])(self));
}
static HRESULT STDMETHODCALLTYPE hkGetState(void* self, DWORD n, LPVOID p) {
    DevHook* d = devOf(self);
    HRESULT hr = d->state(self, n, p);
    return reacquire(self, hr) ? d->state(self, n, p) : hr;
}
static HRESULT STDMETHODCALLTYPE hkGetData(void* self, DWORD cb, LPDIDEVICEOBJECTDATA p, LPDWORD n, DWORD f) {
    DevHook* d = devOf(self);
    DWORD want = n ? *n : 0;
    HRESULT hr = d->data(self, cb, p, n, f);
    if (!reacquire(self, hr)) return hr;
    if (n) *n = want;
    return d->data(self, cb, p, n, f);
}
static HRESULT STDMETHODCALLTYPE hkCreateDevice(void* self, REFGUID g, void** out, LPUNKNOWN u) {
    HRESULT hr = s_createDevice(self, g, out, u);
    wlog("DirectInput device %08lX: hr %08lX", g.Data1, hr);
    if (FAILED(hr)) return hr;
    // The game upgrades some devices to IDirectInputDevice2, which may carry its own vtable.
    IDirectInputDevice2A* d2 = nullptr;
    ((IUnknown*)*out)->QueryInterface(IID_IDirectInputDevice2A, (void**)&d2);
    void* objs[2] = { *out, d2 };
    for (void* o : objs) {
        if (!o || devOf(o) || s_devCount == 16) continue;
        void** vt = *(void***)o;
        s_dev[s_devCount++] = { vt, (PFN_GetState)vt[9], (PFN_GetData)vt[10] };
        swapPtr(&vt[9], (void*)hkGetState);
        swapPtr(&vt[10], (void*)hkGetData);
    }
    if (d2) d2->Release();
    return hr;
}
static HRESULT WINAPI hkDirectInputCreateA(HINSTANCE i, DWORD v, LPDIRECTINPUTA* out, LPUNKNOWN u) {
    static PFN_DICreate real = (PFN_DICreate)GetProcAddress(LoadLibraryA("dinput.dll"), "DirectInputCreateA");
    if (!real) return DIERR_GENERIC;
    HRESULT hr = real(i, v, out, u);
    wlog("DirectInputCreate version %lX: hr %08lX", v, hr);
    if (SUCCEEDED(hr) && !s_diVt) {
        s_diVt = *(void***)*out;
        s_createDevice = (PFN_CreateDevice)s_diVt[3];
        swapPtr(&s_diVt[3], (void*)hkCreateDevice);
    }
    return hr;
}

// ---- import table patching (game executable only) ----
static bool patchImport(const char* dll, const char* name, void* fn) {
    BYTE* base = (BYTE*)GetModuleHandleA(nullptr);
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((char*)base + d->Name, dll) || !d->OriginalFirstThunk) continue;
        auto o = (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        auto t = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; o->u1.AddressOfData; o++, t++) {
            if (IMAGE_SNAP_BY_ORDINAL(o->u1.Ordinal)) continue;
            if (!strcmp((char*)((IMAGE_IMPORT_BY_NAME*)(base + o->u1.AddressOfData))->Name, name))
                return swapPtr((void**)&t->u1.Function, fn);
        }
    }
    wlog("import %s!%s not found", dll, name);
    return false;
}
void installHooks() {
    int n = 0;
    if (cfg.fixClock) {
        n += patchImport("KERNEL32.dll", "GetTickCount", (void*)hkTicks);
        n += patchImport("WINMM.dll", "timeGetTime", (void*)hkTicks);
    }
    n += patchImport("USER32.dll", "GetClientRect", (void*)hkGetClientRect);
    n += patchImport("USER32.dll", "ClientToScreen", (void*)hkClientToScreen);
    n += patchImport("USER32.dll", "ScreenToClient", (void*)hkScreenToClient);
    n += patchImport("USER32.dll", "GetCursorPos", (void*)hkGetCursorPos);
    n += patchImport("USER32.dll", "SetCursorPos", (void*)hkSetCursorPos);
    n += patchImport("USER32.dll", "PeekMessageA", (void*)hkPeekMessageA);
    n += patchImport("GDI32.dll", "CreateFontIndirectA", (void*)hkCreateFontIndirectA);
    n += patchImport("GDI32.dll", "CreateFontA", (void*)hkCreateFontA);
    n += patchImport("DINPUT.dll", "DirectInputCreateA", (void*)hkDirectInputCreateA);
    wlog("%d import hooks installed", n);
}

static void loadConfig() {
    char ini[MAX_PATH], b[64];
    sprintf_s(ini, "%smw3wrap.ini", g_dir);
    auto geti = [&](const char* k, int d) { return (int)GetPrivateProfileIntA("mw3wrap", k, d, ini); };
    GetPrivateProfileStringA("mw3wrap", "MaxFPS", "60", b, sizeof b, ini);
    cfg.maxFps = atof(b);
    cfg.vsync = geti("VSync", cfg.vsync);
    cfg.renderScale = geti("RenderScale", cfg.renderScale);
    cfg.stretch = geti("Stretch", cfg.stretch);
    cfg.windowed = geti("Windowed", cfg.windowed);
    cfg.mipmaps = geti("Mipmaps", cfg.mipmaps);
    cfg.anisotropy = geti("Anisotropy", cfg.anisotropy);
    cfg.fixClock = geti("FixClock", cfg.fixClock);
    cfg.confineMouse = geti("ConfineMouse", cfg.confineMouse);
    cfg.shotSeconds = geti("DebugShotSeconds", cfg.shotSeconds);
    cfg.log = geti("Log", cfg.log);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    g_self = inst;
    QueryPerformanceFrequency(&s_freq);
    QueryPerformanceCounter(&s_start);
    InitializeCriticalSection(&s_logCs);
    GetModuleFileNameA(inst, g_dir, MAX_PATH);
    if (char* s = strrchr(g_dir, '\\')) s[1] = 0;
    loadConfig();
    if (cfg.log) {
        char p[MAX_PATH];
        sprintf_s(p, "%smw3wrap.log", g_dir);
        s_log = _fsopen(p, "w", _SH_DENYNO);
    }
    SetProcessDPIAware(); // otherwise Windows scales the window a second time
    wlog("MW3 wrapper loaded; Windows uptime %.1f h, max %.0f fps", GetTickCount64() / 3600000.0, cfg.maxFps);
    installHooks();
    return TRUE;
}
