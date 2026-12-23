// Widescreen missions. The menus are 640x480 pictures and stay 4:3; missions run in their own video
// mode, so those modes are widened in memory. All addresses are for Mech3.exe 1.2 and are checked
// before anything is changed. The file on disk is never touched.
#include "common.h"
#include <math.h>
#include <string.h>

bool g_inMission;

enum { MODE_MENU = 5 /* 640x480 */, MODE_800 = 6 };
typedef int(__fastcall* PFN_SetMode)(int id);
typedef int(__fastcall* PFN_SetFov)(BYTE* node, int, float h, float v);
static const PFN_SetMode realSetMode = (PFN_SetMode)0x4AB6B0; // returns the previous id, or the new one

static void write(DWORD at, const void* p, size_t n) {
    DWORD old;
    if (!VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy((void*)at, p, n);
    VirtualProtect((void*)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, n);
}
static void redirectCall(DWORD at, void* to) {
    DWORD rel = (DWORD)to - (at + 5);
    write(at + 1, &rel, 4);
}
static bool callsTo(DWORD at, DWORD target) {
    return *(BYTE*)at == 0xE8 && at + 5 + *(DWORD*)(at + 1) == target;
}

static bool s_wideModes;
static void refitCamera();
static int widen(int id) { return s_wideModes && id <= MODE_MENU ? MODE_800 : id; }
static int __fastcall missionMode(int id) { // entering or resuming a mission
    g_inMission = true;
    int use = widen(id);
    wlog("mission starts: mode %d%s", id, use != id ? " -> widescreen" : "");
    int got = realSetMode(use);
    refitCamera();
    return got;
}
static int __fastcall optionsMode(int id) { // changed in the options; the result is saved as the player's choice
    if (!g_inMission) return realSetMode(id);
    int use = widen(id), got = realSetMode(use);
    refitCamera();
    return got == use ? id : got;
}
static int __fastcall menuMode(int id) {
    g_inMission = false;
    int got = realSetMode(id);
    refitCamera();
    return got;
}

// The HUD is placed by a list of pixel positions per video mode (hud.zrd), written for 4:3. Move the
// right-hand items to the real right edge and keep the middle ones in the middle.
typedef void(__fastcall* PFN_LoadHud)(void* hud, int, void* mech);
typedef void*(__fastcall* PFN_FindKey)(void* list, const char* key);
typedef int(__fastcall* PFN_ReadPoint)(void* value, int* xy);
static const PFN_LoadHud realLoadHud = (PFN_LoadHud)0x43BB80;
static bool s_loadingHud;
static int s_classicW[11], s_wideW[11]; // by mode id
static void __fastcall loadHud(void* hud, int, void* mech) {
    s_loadingHud = true;
    realLoadHud(hud, 0, mech);
    s_loadingHud = false;
}
static int __fastcall hkGetPoint(void* list, const char* key, int* xy) {
    int ok = ((PFN_ReadPoint)0x556C70)(((PFN_FindKey)0x5569E0)(list, key), xy);
    if (!ok || !s_loadingHud || !strcmp(key, "size")) return ok;
    int id = ((int(*)())0x40D9D0)();
    if (id < MODE_800 || id > 10) return ok;
    int extra = s_wideW[id] - s_classicW[id], x = xy[0];
    if (x > s_classicW[id] * 3 / 5) xy[0] += extra;
    else if (x > s_classicW[id] * 3 / 10) xy[0] += extra / 2;
    return ok;
}

// The game widens the horizontal field of view in proportion to the screen's shape. Angles do not
// scale like that, and on a wide screen everything would look squashed. Keep what 4:3 shows and
// add picture at the sides instead.
static PFN_SetFov s_setBase, s_setZoomed;
static void correctFov(BYTE* node) {
    if (!node || !g_win.logicalH) return;
    BYTE* cam = *(BYTE**)(node + 0x38);
    if (!cam || *(int*)(node + 0x34) != 1) return; // not a camera
    float &h = *(float*)(cam + 0xE8), v = *(float*)(cam + 0xEC);
    double shape = double(g_win.logicalW) / g_win.logicalH, classic = 4.0 / 3;
    if (shape < 1.4 || v <= 0 || fabs(h / v / shape - 1) > 0.02) return; // only views shaped like the screen
    double half = atan(tan(v * classic / 2) * shape / classic);
    LOG_ONCE("field of view %.1f x %.1f degrees -> %.1f", h * 57.29578, v * 57.29578, half * 2 * 57.29578);
    h = float(half * 2);
    *(float*)(cam + 0xF0) = float(half);
    *(float*)(cam + 0x1D4) = float(1 / tan(half));
}
static int __fastcall hkSetBase(BYTE* node, int, float h, float v) { int r = s_setBase(node, 0, h, v); if (!r) correctFov(node); return r; }
static int __fastcall hkSetZoomed(BYTE* node, int, float h, float v) { int r = s_setZoomed(node, 0, h, v); if (!r) correctFov(node); return r; }
// The game sets up the main camera before it changes the video mode, so fit it to the new shape.
static void refitCamera() {
    BYTE* node = ((BYTE*(*)())0x40D5E0)();
    if (!s_setBase || !node || !g_win.logicalH || *(int*)(node + 0x34) != 1) return;
    BYTE* cam = *(BYTE**)(node + 0x38);
    if (!cam) return;
    float v = *(float*)(cam + 0xE4); // without zoom
    if (v > 0) hkSetBase(node, 0, v * g_win.logicalW / g_win.logicalH, v);
}

// Both functions begin "make room; test ecx,ecx; jne +0Ch". Copy that with a long jump, then hook.
static PFN_SetFov detour(DWORD fn, int room, void* hook) {
    BYTE* t = (BYTE*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return nullptr;
    memcpy(t, (void*)fn, room + 2);
    BYTE* p = t + room + 2;
    DWORD next = fn + room + 4;
    p[0] = 0x0F; p[1] = 0x85; *(DWORD*)(p + 2) = next + 0x0C - (DWORD)(p + 6);
    p[6] = 0xE9; *(DWORD*)(p + 7) = next - (DWORD)(p + 11);
    BYTE j[5] = { 0xE9 };
    *(DWORD*)(j + 1) = (DWORD)hook - (fn + 5);
    write(fn, j, 5);
    return (PFN_SetFov)t;
}

void patchGame() {
    // {set-mode call, replacement}
    struct { DWORD at; void* fn; } calls[] = {
        { 0x480CEF, (void*)missionMode }, { 0x481197, (void*)missionMode }, { 0x4AB968, (void*)optionsMode },
        { 0x481FDA, (void*)menuMode }, { 0x438C98, (void*)menuMode } };
    // Places that hold each mode's width; the byte before is the "mov reg," opcode.
    struct { int w, h; DWORD at[4]; } modes[] = {
        { 800, 600, { 0x57A279, 0x40D8BC, 0x40D8CB, 0x40D8DA } }, { 1024, 768, { 0x57A2A1, 0x40D8E9, 0x40D8F8, 0x40D907 } },
        { 1152, 864, { 0x57A2C6, 0x40D913, 0x40D922, 0x40D931 } }, { 1280, 1024, { 0x57A2EB, 0x40D93D, 0x40D94C, 0x40D95B } },
        { 1600, 1200, { 0x57A310, 0x40D967, 0x40D976, 0x40D985 } } };
    static const BYTE base[] = { 0x83, 0xEC, 0x0C, 0x85, 0xC9, 0x75, 0x0C }, zoom[] = { 0x51, 0x85, 0xC9, 0x75, 0x0C };

    BYTE* exe = (BYTE*)GetModuleHandleA(nullptr);
    auto nt = (IMAGE_NT_HEADERS*)(exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew);
    bool ok = exe == (BYTE*)0x400000 && nt->OptionalHeader.SizeOfImage > 0x200000;
    if (ok) for (auto& c : calls) ok = ok && callsTo(c.at, 0x4AB6B0);
    if (!ok) { wlog("unknown Mech3.exe version: widescreen is off"); return; }
    for (auto& c : calls) redirectCall(c.at, c.fn);
    if (!cfg.widescreen) return;

    for (auto& m : modes) for (int i = 0; i < 4; i++)
        ok = ok && *(int*)m.at[i] == m.w && ((BYTE*)m.at[i])[-1] == (i ? 0xB9 : 0xB8);
    DWORD hudCalls[] = { 0x41CDE3, 0x41CE59, 0x43B4B2 };
    for (DWORD a : hudCalls) ok = ok && callsTo(a, 0x43BB80);
    ok = ok && callsTo(0x557110, 0x5569E0) && callsTo(0x55711B, 0x556C70);
    ok = ok && !memcmp((void*)0x4F3D90, base, sizeof base) && !memcmp((void*)0x4F3B90, zoom, sizeof zoom);
    double shape = double(GetSystemMetrics(SM_CXSCREEN)) / GetSystemMetrics(SM_CYSCREEN);
    if (!ok) { wlog("unexpected code in Mech3.exe: widescreen is off"); return; }
    if (shape < 1.4) { wlog("monitor is not wide"); return; }
    if (shape > 3.6) shape = 3.6;
    int id = MODE_800;
    for (auto& m : modes) {
        int w = int(m.h * shape / 8 + 0.5) * 8;
        for (DWORD a : m.at) write(a, &w, 4);
        s_classicW[id] = m.w; s_wideW[id++] = w;
    }
    for (DWORD a : hudCalls) redirectCall(a, (void*)loadHud);
    BYTE jmp[5] = { 0xE9 };
    *(DWORD*)(jmp + 1) = (DWORD)hkGetPoint - (0x557110 + 5);
    write(0x557110, jmp, 5);
    s_setBase = detour(0x4F3D90, 3, (void*)hkSetBase);
    s_setZoomed = detour(0x4F3B90, 1, (void*)hkSetZoomed);
    s_wideModes = true;
    wlog("widescreen missions on, shape %.2f:1", shape);
}
