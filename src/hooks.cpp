// Everything that is not graphics: DLL entry, config, clock, frame limiter, window and input.
#include "launcher.h"
#define DIRECTINPUT_VERSION 0x0500
#include <algorithm>
#include <dinput.h>
#include <shobjidl.h>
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

static void waitForFrame();
void frameLimit() {
    waitForFrame();
    fireTick(nowSeconds());
}
static void waitForFrame() {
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
    // Every mode the game was made with is 4:3 (1280x1024 too, on the monitors of the time). Only
    // the wide mission modes from game.cpp have another shape.
    double shape = double(g_win.logicalW) / g_win.logicalH;
    if (shape < 1.4) shape = 4.0 / 3;
    int w = cw, h = int(cw / shape + 0.5);
    if (h > ch) { h = ch; w = int(ch * shape + 0.5); }
    if (cw - w < 8 && ch - h < 8) { w = cw; h = ch; } // hide rounding slivers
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
static bool s_active = true; // our window is the one in use
// In a window the game has the mouse until the player goes to another program, and gets it back with a click in
// the picture. In between, Windows shows its own pointer everywhere and the game does not see the mouse.
static bool s_released;
static bool s_waitRelease; // the click that gives the mouse back is not meant for the game
static bool s_inBox;       // one of the game's message boxes is open, see boxMessages()
static bool gameHasMouse() { return s_active && !s_released && GetForegroundWindow() == g_win.hwnd; }
static void confine(bool on) {
    // In a window the menus leave the mouse free, so the title bar and other programs stay reachable.
    if (cfg.displayMode == DM_WINDOWED && (!g_inMission || s_released || s_inBox)) on = false;
    if (!on || !cfg.confineMouse || !g_win.hwnd) { ClipCursor(nullptr); return; }
    RECT r = g_win.view;
    MapWindowPoints(g_win.hwnd, nullptr, (POINT*)&r, 2);
    ClipCursor(&r);
}
static void updateClient() {
    RECT r;
    GetClientRect(g_win.hwnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return; // minimised
    int hidden = cfg.displayMode == DM_BORDERLESS && r.bottom > 1 ? 1 : 0; // see placeWindow
    g_win.clientW = r.right; g_win.clientH = r.bottom - hidden; g_win.hiddenRows = hidden;
    computeView();
}

// ---- display modes ----
static const char* kModeNames[] = { "borderless", "fullscreen", "windowed" };
RECT g_windowRect;
HMONITOR g_monitor;
const Shape kShapes[kShapeCount] = { { L"auto", L"Match the screen or window (recommended)", 0 }, { L"4:3", L"4:3, as in 1999", 4 / 3.0 },
    { L"16:10", L"16:10", 1.6 }, { L"16:9", L"16:9", 16 / 9.0 }, { L"21:9", L"21:9", 64 / 27.0 }, { L"32:9", L"32:9", 32 / 9.0 } };
static bool s_placing;
static char s_ini[MAX_PATH];

static void saveWindowRect() {
    if (!g_win.hwnd || cfg.displayMode != DM_WINDOWED || IsIconic(g_win.hwnd) || IsZoomed(g_win.hwnd)) return;
    GetWindowRect(g_win.hwnd, &g_windowRect);
}
static SIZE windowSize(const RECT& screen) { // of the picture inside a new window
    if (cfg.windowW > 0 && cfg.windowH > 0) return { cfg.windowW, cfg.windowH };
    return { (screen.right - screen.left) * 2 / 3, (screen.bottom - screen.top) * 2 / 3 }; // in the screen's own shape
}
SIZE pictureArea() {
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(g_monitor ? g_monitor : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    if (cfg.displayMode != DM_WINDOWED) return { mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top };
    if (IsRectEmpty(&g_windowRect)) return windowSize(mi.rcMonitor);
    RECT frame = {};
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    return { std::max(1L, g_windowRect.right - g_windowRect.left - frame.right + frame.left), std::max(1L, g_windowRect.bottom - g_windowRect.top - frame.bottom + frame.top) };
}
static void placeWindow() {
    HWND h = g_win.hwnd;
    MONITORINFO mi = { sizeof mi };
    static bool placed;
    GetMonitorInfoA(!placed && g_monitor ? g_monitor : MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
    placed = true;
    RECT r = mi.rcMonitor;
    LONG style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS; // the boxes let the taskbar minimise it
    if (cfg.displayMode == DM_WINDOWED) {
        style = WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        if (IsRectEmpty(&g_windowRect) || !MonitorFromRect(&g_windowRect, MONITOR_DEFAULTTONULL)) {
            SIZE z = windowSize(r);
            RECT c = { 0, 0, z.cx, z.cy };
            AdjustWindowRect(&c, style, FALSE);
            int ww = c.right - c.left, wh = c.bottom - c.top;
            g_windowRect.left = (mi.rcWork.left + mi.rcWork.right - ww) / 2;
            g_windowRect.top = std::max(mi.rcWork.top, (mi.rcWork.top + mi.rcWork.bottom - wh) / 2);
            g_windowRect.right = g_windowRect.left + ww; g_windowRect.bottom = g_windowRect.top + wh;
        }
        r = g_windowRect;
    }
    // The graphics driver takes over the display for an OpenGL window of exactly the screen's size. With
    // HDR on, that switches the monitor to SDR and back: a black flash and different colours. One row
    // more, below the screen edge, keeps borderless with the desktop. Fullscreen still gets the display.
    if (cfg.displayMode == DM_BORDERLESS) r.bottom++;
    s_placing = true;
    if (GetWindowLongA(h, GWL_STYLE) != style) SetWindowLongA(h, GWL_STYLE, style);
    LONG ex = GetWindowLongA(h, GWL_EXSTYLE) & ~(WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME | WS_EX_TOPMOST);
    SetWindowLongA(h, GWL_EXSTYLE, ex);
    bool top = cfg.displayMode == DM_FULLSCREEN && s_active;
    SetWindowPos(h, top ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    s_placing = false;
    updateClient();
}
static void toggleWindowed() { // Alt+Enter
    static int full = cfg.displayMode == DM_WINDOWED ? DM_BORDERLESS : cfg.displayMode;
    saveWindowRect();
    s_released = false;
    if (cfg.displayMode == DM_WINDOWED) cfg.displayMode = full;
    else { full = cfg.displayMode; cfg.displayMode = DM_WINDOWED; }
    placeWindow();
    confine(true);
    presentAgain();
    wlog("Alt+Enter: %s, client %dx%d", kModeNames[cfg.displayMode], g_win.clientW, g_win.clientH);
}
// Windows leaves the game off the taskbar, so ask for a button; without one a minimised game is hard to find.
static void addTaskbarButton() {
    if (!g_win.hwnd) return;
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ITaskbarList* bar = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskbarList, (void**)&bar);
    if (SUCCEEDED(hr)) {
        hr = bar->HrInit();
        if (SUCCEEDED(hr)) hr = bar->AddTab(g_win.hwnd);
        bar->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    LOG_ONCE("taskbar button: hr %08lX", hr);
}
static void activated(bool on) {
    if (on == s_active) { confine(on); return; }
    s_active = on;
    s_released = cfg.displayMode == DM_WINDOWED;
    wlog("%s", on ? "game in front" : "game in background");
    musicBackground(!on);
    confine(on);
    addTaskbarButton();
    if (cfg.displayMode == DM_WINDOWED) return;
    if (cfg.displayMode == DM_BORDERLESS) {
        // It would cover the desktop on a single monitor. With more, the player may want to keep it in view.
        if (!on && GetSystemMetrics(SM_CMONITORS) < 2) ShowWindowAsync(g_win.hwnd, SW_SHOWMINNOACTIVE);
        return;
    }
    if (on) SetWindowPos(g_win.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    else {
        SetWindowPos(g_win.hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ShowWindowAsync(g_win.hwnd, SW_SHOWMINNOACTIVE);
    }
}

static bool pointerInPicture() {
    POINT p;
    return GetCursorPos(&p) && ScreenToClient(g_win.hwnd, &p) && PtInRect(&g_win.view, p);
}
static bool clickedPicture() { // true: the click only gave the mouse back
    if (!s_released || !s_active) return false;
    s_released = false;
    s_waitRelease = true;
    SetCursor(nullptr);
    if (g_inMission && !s_inBox) { // start aiming from the middle, not from where the click was
        POINT c = { (g_win.view.left + g_win.view.right) / 2, (g_win.view.top + g_win.view.bottom) / 2 };
        LONG move[2];
        ClientToScreen(g_win.hwnd, &c);
        SetCursorPos(c.x, c.y);
        syncMenuPointer(move, 0.5, 0.5);
    }
    confine(true);
    wlog("mouse given to the game");
    return true;
}
static bool isPress(UINT m) { return m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN; }

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST && m != WM_MOUSEWHEEL) {
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) };
        if (isPress(m) && PtInRect(&g_win.view, p) && clickedPicture()) return 0;
        p = toLogical(p);
        l = MAKELPARAM(p.x, p.y);
    }
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (w == SIZE_MINIMIZED) return DefWindowProcA(h, m, w, l); // the game need not hear about a 0x0 window
        updateClient();
        if (!s_placing) { confine(s_active); presentAgain(); }
        l = MAKELPARAM(g_win.logicalW, g_win.logicalH);
        break;
    case WM_EXITSIZEMOVE: saveWindowRect(); confine(s_active); break;
    case WM_PAINT: presentAgain(); break;
    case WM_ACTIVATEAPP: activated(w != 0); break;
    case WM_SETFOCUS: confine(true); break;
    case WM_SETCURSOR: // the game draws its own pointer
        if (LOWORD(l) == HTCLIENT && gameHasMouse() && (cfg.displayMode != DM_WINDOWED || pointerInPicture())) { SetCursor(nullptr); return TRUE; }
        return DefWindowProcA(h, m, w, l);
    case WM_SYSKEYDOWN:
        if (w == VK_RETURN) { if (!(l & (1 << 30))) toggleWindowed(); return 0; } // bit 30: key repeat
        break;
    case WM_SYSCHAR: if (w == VK_RETURN) return 0; break; // no beep
    case WM_DESTROY:
        saveWindowRect();
        if (cfg.displayMode == DM_WINDOWED) {
            char b[96];
            sprintf_s(b, "%ld,%ld,%ld,%ld", g_windowRect.left, g_windowRect.top, g_windowRect.right, g_windowRect.bottom);
            WritePrivateProfileStringA("mw3wrap", "WindowRect", b, s_ini);
        }
        ClipCursor(nullptr);
        g_win.hwnd = nullptr;
        break;
    case WM_SYSCOMMAND: // no screen saver, no menu mode from a stray Alt press
        if (s_inBox && (w & 0xFFF0) == SC_CLOSE) { PostMessageA(h, m, w, l); return 0; } // after the box, not in the middle of it
        if ((w & 0xFFF0) == SC_SCREENSAVE || (w & 0xFFF0) == SC_MONITORPOWER || (w & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    }
    return s_wide ? CallWindowProcW(s_oldProc, h, m, w, l) : CallWindowProcA(s_oldProc, h, m, w, l);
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
    if (cfg.displayMode == DM_WINDOWED && GetWindowLongA(g_win.hwnd, GWL_STYLE) & WS_THICKFRAME) updateClient(); // stay where the player put it
    else placeWindow();
    addTaskbarButton();
    wlog("mode %dx%d -> client %dx%d, image at %ld,%ld-%ld,%ld", w, h, g_win.clientW, g_win.clientH,
         g_win.view.left, g_win.view.top, g_win.view.right, g_win.view.bottom);
    if (gameHasMouse()) SetCursor(nullptr);
    confine(GetForegroundWindow() == g_win.hwnd);
}

// The game sees a window at 0,0 whose client area is exactly the resolution it asked for.
static BOOL WINAPI hkGetClientRect(HWND h, LPRECT r) {
    if (h && h == g_win.hwnd) { *r = { 0, 0, g_win.logicalW, g_win.logicalH }; return TRUE; }
    return GetClientRect(h, r);
}
static BOOL WINAPI hkClientToScreen(HWND h, LPPOINT p) { return h && h == g_win.hwnd ? TRUE : ClientToScreen(h, p); }
static BOOL WINAPI hkScreenToClient(HWND h, LPPOINT p) { return h && h == g_win.hwnd ? TRUE : ScreenToClient(h, p); }
// The game hides the Windows pointer for good when it sets its display mode. In a window that also hides it on
// the title bar and edges. WM_SETCURSOR decides instead, so only keep the count the game expects.
static int WINAPI hkShowCursor(BOOL show) {
    static int count;
    return show ? ++count : --count;
}
static BOOL WINAPI hkGetCursorPos(LPPOINT p) {
    static POINT last; // where the game last had the pointer, so that the title bar does not steer the mech
    if (!GetCursorPos(p)) return FALSE;
    if (!g_win.hwnd) return TRUE;
    if (s_released) { *p = last; return TRUE; }
    ScreenToClient(g_win.hwnd, p);
    *p = toLogical(*p);
    if (GetForegroundWindow() == g_win.hwnd) last = *p;
    return TRUE;
}
static BOOL WINAPI hkSetCursorPos(int x, int y) {
    if (!g_win.hwnd) return SetCursorPos(x, y);
    if (GetForegroundWindow() != g_win.hwnd) return TRUE; // leave the desktop pointer alone
    if (s_released) return TRUE;
    POINT p = toClient({ x, y });
    ClientToScreen(g_win.hwnd, &p);
    return SetCursorPos(p.x, p.y);
}
static ULONGLONG s_lastPeek; // when the game last looked at its messages
static int s_flips;          // pictures shown since then
static BOOL WINAPI hkPeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT f) {
    s_lastPeek = GetTickCount64();
    s_flips = 0;
    if (s_inBox) { // it was closed
        s_inBox = false;
        if (cfg.displayMode == DM_WINDOWED && g_inMission && !pointerInPicture()) s_released = true;
        confine(s_active);
    }
    presentIfPending();
    return PeekMessageA(m, h, a, b, f);
}

// The games' message boxes ("Do you want to reassign it?") draw and read the mouse but never look at the
// window's messages. After five seconds Windows calls that "Not Responding" and covers the game with a
// lifeless copy that takes every click. Looking at the queue is enough to prevent it; nothing is removed.
//
// In a window, that also left the title bar and edges dead until the box was closed. So handle the mouse
// messages of the frame here. The boxes themselves read the mouse through DirectInput.
static void boxMessages() {
    if (!s_inBox) { s_inBox = true; confine(s_active); }
    MSG m;
    while (g_win.hwnd && PeekMessageA(&m, g_win.hwnd, WM_NCMOUSEMOVE, WM_NCXBUTTONDBLCLK, PM_REMOVE)) DispatchMessageA(&m);
    while (g_win.hwnd && PeekMessageA(&m, g_win.hwnd, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) { // also updates the pointer's shape
        POINT p = { (short)LOWORD(m.lParam), (short)HIWORD(m.lParam) };
        if (isPress(m.message) && PtInRect(&g_win.view, p)) clickedPicture();
    }
}
void stayResponsive() {
    if (!g_win.hwnd || GetWindowThreadProcessId(g_win.hwnd, nullptr) != GetCurrentThreadId()) return;
    if (cfg.displayMode == DM_WINDOWED && ++s_flips > 3) boxMessages();
    if (GetTickCount64() - s_lastPeek < 1000) return;
    MSG m;
    PeekMessageA(&m, nullptr, 0, 0, PM_NOREMOVE);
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

// The game pretends to be a screen saver, which disabled Alt+Tab on Windows 95 and 98.
static BOOL WINAPI hkSystemParametersInfoA(UINT a, UINT p, PVOID v, UINT f) {
    if (a != SPI_SETSCREENSAVERRUNNING) return SystemParametersInfoA(a, p, v, f);
    wlog("request to %s Alt+Tab ignored", p ? "disable" : "enable");
    if (v) *(BOOL*)v = FALSE;
    return TRUE;
}

// Windows recognises Mech3.exe and applies its "IgnoreAltTab" compatibility fix: a keyboard hook in
// AcGenral.dll that swallows Alt+Tab and the Windows key. Refuse that hook, and only that one.
static HHOOK WINAPI hkCompatHook(int id, HOOKPROC p, HINSTANCE i, DWORD t) {
    if (id != WH_KEYBOARD_LL) return SetWindowsHookExA(id, p, i, t);
    wlog("Alt+Tab block by Windows' compatibility layer refused");
    return (HHOOK)1;
}

// ---- DirectInput: the system DLL still works; it just has to survive focus changes ----
typedef HRESULT(WINAPI* PFN_DICreate)(HINSTANCE, DWORD, LPDIRECTINPUTA*, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateDevice)(void*, REFGUID, void**, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetState)(void*, DWORD, LPVOID);
typedef HRESULT(STDMETHODCALLTYPE* PFN_GetData)(void*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Acquire)(void*);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SetCoop)(void*, HWND, DWORD);

struct DevHook { void** vt; PFN_GetState state; PFN_GetData data; PFN_SetCoop coop; };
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
// In a window the menus do not hold the mouse, so the game's pointer has to stay with the real one.
// Otherwise the real one drifts out of the window unseen and the next click lands in another program.
static void followPointer(DIMOUSESTATE* m) {
    if (s_released) { memset(m, 0, sizeof *m); return; }
    if (s_waitRelease) {
        s_waitRelease = false;
        for (BYTE& b : m->rgbButtons) { if (b & 0x80) s_waitRelease = true; b = 0; }
    }
    if (cfg.displayMode != DM_WINDOWED || (g_inMission && !s_inBox) || !g_win.hwnd) return;
    const RECT& v = g_win.view;
    POINT p;
    if (v.right <= v.left || v.bottom <= v.top || !GetCursorPos(&p)) return;
    ScreenToClient(g_win.hwnd, &p);
    if (!PtInRect(&v, p)) memset(m->rgbButtons, 0, sizeof m->rgbButtons); // a click on the title bar or outside
    double x = double(p.x - v.left) / (v.right - v.left), y = double(p.y - v.top) / (v.bottom - v.top);
    syncMenuPointer(&m->lX, x < 0 ? 0 : x > 1 ? 1 : x, y < 0 ? 0 : y > 1 ? 1 : y);
}
static HRESULT STDMETHODCALLTYPE hkGetState(void* self, DWORD n, LPVOID p) {
    DevHook* d = devOf(self);
    HRESULT hr = d->state(self, n, p);
    if (reacquire(self, hr)) hr = d->state(self, n, p);
    if (SUCCEEDED(hr) && n == sizeof(DIMOUSESTATE)) followPointer((DIMOUSESTATE*)p);
    return hr;
}
static HRESULT readData(void* self, DWORD cb, LPDIDEVICEOBJECTDATA p, LPDWORD n, DWORD f) {
    DevHook* d = devOf(self);
    DWORD want = n ? *n : 0;
    HRESULT hr = d->data(self, cb, p, n, f);
    if (!reacquire(self, hr)) return hr;
    if (n) *n = want;
    return d->data(self, cb, p, n, f);
}
// The games read the keyboard queue in two places: every frame starts by emptying it, and the screen
// that assigns a new key then asks for a single event. With a steady frame rate almost every key press
// arrives while the frame limiter waits, so the first reader took it and the second never saw it. Keep
// what the first one read and hand it to the second.
static void* s_keyboard;
static HRESULT STDMETHODCALLTYPE hkGetData(void* self, DWORD cb, LPDIDEVICEOBJECTDATA p, LPDWORD n, DWORD f) {
    static DIDEVICEOBJECTDATA kept[256];
    static DWORD count, next;
    static bool asked; // a single event was requested since the queue was last emptied
    if (self != s_keyboard || !p || !n || cb != sizeof(DIDEVICEOBJECTDATA) || f) return readData(self, cb, p, n, f);
    if (*n == 1) {
        asked = true;
        if (next == count) return readData(self, cb, p, n, f);
        *p = kept[next++];
        return DI_OK;
    }
    HRESULT hr = readData(self, cb, p, n, f);
    if (!asked) next = count = 0; // nobody is waiting for a key, so forget the old ones
    asked = false;
    if (next) { memmove(kept, kept + next, (count - next) * sizeof *kept); count -= next; next = 0; }
    if (SUCCEEDED(hr)) for (DWORD i = 0; i < *n && count < 256; i++) kept[count++] = p[i];
    return hr;
}
static HRESULT STDMETHODCALLTYPE hkSetCoop(void* self, HWND h, DWORD f) {
    DevHook* d = devOf(self);
    DWORD want = f;
    // The game wants the mouse to itself, which does not suit a window. Force feedback needs
    // exclusive use, so everything else keeps what it asked for.
    DIDEVICEINSTANCEA di = { sizeof di };
    if (SUCCEEDED(((IDirectInputDeviceA*)self)->GetDeviceInfo(&di)) && GET_DIDEVICE_TYPE(di.dwDevType) == DIDEVTYPE_MOUSE)
        want = (f & ~DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE;
    HRESULT hr = d->coop(self, h, want);
    wlog("DirectInput cooperative level %lX -> %lX: hr %08lX", f, want, hr);
    return hr;
}
static HRESULT STDMETHODCALLTYPE hkCreateDevice(void* self, REFGUID g, void** out, LPUNKNOWN u) {
    HRESULT hr = s_createDevice(self, g, out, u);
    wlog("DirectInput device %08lX: hr %08lX", g.Data1, hr);
    if (FAILED(hr)) return hr;
    if (g == GUID_SysKeyboard) s_keyboard = *out;
    // The game upgrades some devices to IDirectInputDevice2, which may carry its own vtable.
    IDirectInputDevice2A* d2 = nullptr;
    ((IUnknown*)*out)->QueryInterface(IID_IDirectInputDevice2A, (void**)&d2);
    void* objs[2] = { *out, d2 };
    for (void* o : objs) {
        if (!o || devOf(o) || s_devCount == 16) continue;
        void** vt = *(void***)o;
        s_dev[s_devCount++] = { vt, (PFN_GetState)vt[9], (PFN_GetData)vt[10], (PFN_SetCoop)vt[13] };
        swapPtr(&vt[9], (void*)hkGetState);
        swapPtr(&vt[10], (void*)hkGetData);
        swapPtr(&vt[13], (void*)hkSetCoop);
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

// ---- import table patching ----
bool patchImport(HMODULE mod, const char* name, void* fn) {
    BYTE* base = (BYTE*)mod;
    if (!base) return false;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (!d->OriginalFirstThunk) continue;
        auto o = (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        auto t = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; o->u1.AddressOfData; o++, t++) {
            if (IMAGE_SNAP_BY_ORDINAL(o->u1.Ordinal)) continue;
            if (!strcmp((char*)((IMAGE_IMPORT_BY_NAME*)(base + o->u1.AddressOfData))->Name, name))
                return swapPtr((void**)&t->u1.Function, fn);
        }
    }
    wlog("import %s not found", name);
    return false;
}
void installHooks() {
    int n = 0;
    HMODULE exe = GetModuleHandleA(nullptr);
    if (cfg.fixClock) {
        n += patchImport(exe, "GetTickCount", (void*)hkTicks);
        n += patchImport(exe, "timeGetTime", (void*)hkTicks);
    }
    n += patchImport(exe, "GetClientRect", (void*)hkGetClientRect);
    n += patchImport(exe, "ClientToScreen", (void*)hkClientToScreen);
    n += patchImport(exe, "ScreenToClient", (void*)hkScreenToClient);
    n += patchImport(exe, "GetCursorPos", (void*)hkGetCursorPos);
    n += patchImport(exe, "SetCursorPos", (void*)hkSetCursorPos);
    n += patchImport(exe, "ShowCursor", (void*)hkShowCursor);
    n += patchImport(exe, "PeekMessageA", (void*)hkPeekMessageA);
    n += patchImport(exe, "SystemParametersInfoA", (void*)hkSystemParametersInfoA);
    n += patchImport(exe, "CreateFontIndirectA", (void*)hkCreateFontIndirectA);
    n += patchImport(exe, "CreateFontA", (void*)hkCreateFontA);
    n += patchImport(exe, "DirectInputCreateA", (void*)hkDirectInputCreateA);
    if (HMODULE compat = GetModuleHandleA("AcGenral.dll")) patchImport(compat, "SetWindowsHookExA", (void*)hkCompatHook);
    wlog("%d import hooks installed", n);
}

static void loadConfig() {
    char b[96];
    char* ini = s_ini;
    sprintf_s(s_ini, "%smw3wrap.ini", g_dir);
    auto geti = [&](const char* k, int d) { return (int)GetPrivateProfileIntA("mw3wrap", k, d, ini); };
    GetPrivateProfileStringA("mw3wrap", "MaxFPS", "60", b, sizeof b, ini);
    cfg.maxFps = atof(b);
    cfg.vsync = geti("VSync", cfg.vsync);
    cfg.renderScale = geti("RenderScale", cfg.renderScale);
    cfg.stretch = geti("Stretch", cfg.stretch);
    if (geti("Windowed", 0)) cfg.displayMode = DM_WINDOWED; // older settings files
    GetPrivateProfileStringA("mw3wrap", "DisplayMode", "", b, sizeof b, ini);
    for (int i = 0; i < 3; i++) if (!_stricmp(b, kModeNames[i])) cfg.displayMode = i;
    GetPrivateProfileStringA("mw3wrap", "WindowRect", "", b, sizeof b, ini);
    RECT& wr = g_windowRect;
    if (sscanf_s(b, "%ld,%ld,%ld,%ld", &wr.left, &wr.top, &wr.right, &wr.bottom) != 4 || wr.right - wr.left < 200 || wr.bottom - wr.top < 150) wr = {};
    cfg.widescreen = geti("Widescreen", cfg.widescreen);
    cfg.mipmaps = geti("Mipmaps", cfg.mipmaps);
    cfg.anisotropy = geti("Anisotropy", cfg.anisotropy);
    cfg.fixClock = geti("FixClock", cfg.fixClock);
    cfg.gentleSlopes = geti("GentleSlopes", cfg.gentleSlopes);
    cfg.confineMouse = geti("ConfineMouse", cfg.confineMouse);
    cfg.shotSeconds = geti("DebugShotSeconds", cfg.shotSeconds);
    cfg.music = geti("Music", cfg.music);
    cfg.log = geti("Log", cfg.log);
    cfg.launcher = geti("Launcher", cfg.launcher);
    GetPrivateProfileStringA("mw3wrap", "WindowSize", "", b, sizeof b, ini);
    if (sscanf_s(b, "%dx%d", &cfg.windowW, &cfg.windowH) != 2 || cfg.windowW < 320 || cfg.windowH < 240) cfg.windowW = cfg.windowH = 0;
    GetPrivateProfileStringA("mw3wrap", "MissionShape", "", b, sizeof b, ini);
    double sw, sh;
    if (sscanf_s(b, "%lf:%lf", &sw, &sh) == 2 && sw > 0 && sh > 0) {
        cfg.shape = sw / sh;
        for (auto& k : kShapes) if (std::wstring(b, b + strlen(b)) == k.name) cfg.shape = k.value; // "21:9" screens are 64:27
    }
}

// ---- start of the game ----
// DLLs may not open windows while they load, so the launcher runs from the program's entry point.
static BYTE* s_entry;
static BYTE s_entryCode[5];
static void entryCode(const BYTE* p) {
    DWORD old;
    VirtualProtect(s_entry, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(s_entry, p, 5);
    VirtualProtect(s_entry, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), s_entry, 5);
}
static void __cdecl begin() {
    entryCode(s_entryCode);
    if (cfg.launcher || GetAsyncKeyState(VK_SHIFT) < 0) {
        if (!showLauncher()) { wlog("closed in the launcher"); ExitProcess(0); }
        QueryPerformanceCounter(&s_start); // the game's clock starts now
    }
    installMusic(GetModuleHandleA(nullptr));
    patchGame();
}
static __declspec(naked) void entryStub() {
    __asm {
        pushad
        call begin
        popad
        jmp dword ptr [s_entry]
    }
}
static void hookEntry() {
    BYTE* exe = (BYTE*)GetModuleHandleA(nullptr);
    s_entry = exe + ((IMAGE_NT_HEADERS*)(exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew))->OptionalHeader.AddressOfEntryPoint;
    memcpy(s_entryCode, s_entry, 5);
    BYTE jump[5] = { 0xE9 };
    *(DWORD*)(jump + 1) = (DWORD)&entryStub - (DWORD)(s_entry + 5);
    entryCode(jump);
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
    findGame();
    hookEntry();
    return TRUE;
}
