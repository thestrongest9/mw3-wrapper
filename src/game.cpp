// Widescreen missions. The menus are 640x480 pictures and stay 4:3; missions run in their own video
// mode, so those modes are widened in memory. The addresses are for MechWarrior 3 version 1.2 and
// Pirate's Moon version 1.0 and are checked before anything is changed. No file on disk is touched.
#include "common.h"
#include <algorithm>
#include <math.h>
#include <string.h>

bool g_inMission;

enum { MODE_MENU = 5 /* 640x480 */, MODE_800 = 6, MODE_1600 = 10 };
static const int kModeSize[5][2] = { { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 1024 }, { 1600, 1200 } };

// Both games share this code, but it was compiled differently: MechWarrior 3 passes the first two
// parameters in registers (fastcall), Pirate's Moon passes them all on the stack (cdecl).
struct Game {
    const char* name;
    bool stack;            // cdecl
    DWORD setMode;         // (id) returns the previous id, or the new one
    DWORD getMode;         // () current id
    DWORD mainCamera;      // () node of the main camera
    DWORD missionCalls[2], optionsCall, menuCalls[2]; // calls to setMode
    DWORD loadHud, hudCalls[3];                       // and the calls to it
    DWORD getPoint, findKey, readPoint;               // named x,y pair from a data file
    DWORD findKeyCall, readPointCall;                 // where getPoint uses the other two
    DWORD setFov, setZoomedFov;                       // (node, h, v)
    DWORD widths[5][4];    // places that hold each mode's width, right after the opcode
    BYTE widthOp[2];       // that opcode, for the first place and for the rest
    BYTE fovStart[2][7];   // first bytes of the two field of view functions, up to "test; jne +0Ch"
    int fovStartLen[2];
    DWORD pictureSize, pictureBytes; // place that holds the size of the buffer for a whole 16-bit picture; that size
    DWORD pointer, pointerLimit, pointerScale; // menu pointer: x,y; the area it moves in; mouse speed
    DWORD movieVolume;     // place that holds the volume movies are played at, 0 = no movies
};
static const Game kGames[] = {
    { "MechWarrior 3", false, 0x4AB6B0, 0x40D9D0, 0x40D5E0,
      { 0x480CEF, 0x481197 }, 0x4AB968, { 0x481FDA, 0x438C98 },
      0x43BB80, { 0x41CDE3, 0x41CE59, 0x43B4B2 },
      0x557110, 0x5569E0, 0x556C70, 0x557110, 0x55711B,
      0x4F3D90, 0x4F3B90,
      { { 0x57A279, 0x40D8BC, 0x40D8CB, 0x40D8DA }, { 0x57A2A1, 0x40D8E9, 0x40D8F8, 0x40D907 },
        { 0x57A2C6, 0x40D913, 0x40D922, 0x40D931 }, { 0x57A2EB, 0x40D93D, 0x40D94C, 0x40D95B },
        { 0x57A310, 0x40D967, 0x40D976, 0x40D985 } }, { 0xB8, 0xB9 },
      { { 0x83, 0xEC, 0x0C, 0x85, 0xC9, 0x75, 0x0C }, { 0x51, 0x85, 0xC9, 0x75, 0x0C } }, { 5, 3 },
      0x55820E, 0x180000, 0x63D1D8, 0x63D1D0, 0x5ECE48, 0x59AD89 },
    { "Pirate's Moon", true, 0x4AEFE0, 0x40B8E0, 0x40B490,
      { 0x483780, 0x483E08 }, 0x4AF379, { 0x484EE7, 0x4399F5 },
      0x43CC20, { 0x41DC4F, 0x41DCC9, 0x43C549 },
      0x579130, 0x578950, 0x578C20, 0x57913A, 0x579145,
      0x5071E0, 0x507010,
      { { 0x59B533, 0x40B7CC, 0x40B7DB, 0x40B7EA }, { 0x59B55B, 0x40B7F9, 0x40B808, 0x40B817 },
        { 0x59B580, 0x40B823, 0x40B832, 0x40B841 }, { 0x59B5A5, 0x40B84D, 0x40B85C, 0x40B86B },
        { 0x59B5CA, 0x40B877, 0x40B886, 0x40B895 } }, { 0xB8, 0x68 },
      { { 0x8B, 0x4C, 0x24, 0x04, 0x85, 0xC9, 0x75 }, { 0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0, 0x75 } }, { 6, 6 },
      0x57A1BD, 0x3A9800, 0x66EF50, 0x66EF48, 0x6105CC, 0 },
};
static const Game* g; // the one that is running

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
static int realSetMode(int id) {
    return g->stack ? ((int(__cdecl*)(int))g->setMode)(id) : ((int(__fastcall*)(int))g->setMode)(id);
}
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
static int __cdecl missionModeC(int id) { return missionMode(id); }
static int __cdecl optionsModeC(int id) { return optionsMode(id); }
static int __cdecl menuModeC(int id) { return menuMode(id); }

// The HUD is placed by a list of pixel positions per video mode (hud.zrd), written for 4:3. Move the
// right-hand items to the real right edge and keep the middle ones in the middle.
static bool s_loadingHud;
static int s_classicW[MODE_1600 + 1], s_wideW[MODE_1600 + 1]; // by mode id
static void __fastcall loadHud(void* hud, int, void* mech) { // a C++ method, the same in both games
    s_loadingHud = true;
    ((void(__fastcall*)(void*, int, void*))g->loadHud)(hud, 0, mech);
    s_loadingHud = false;
}
static void moveHudPoint(const char* key, int* xy) {
    if (!s_loadingHud || !strcmp(key, "size")) return;
    int id = ((int(*)())g->getMode)();
    if (id < MODE_800 || id > MODE_1600) return;
    int extra = s_wideW[id] - s_classicW[id], x = xy[0];
    if (x > s_classicW[id] * 3 / 5) xy[0] += extra;
    else if (x > s_classicW[id] * 3 / 10) xy[0] += extra / 2;
}
static int __fastcall getPoint(void* list, const char* key, int* xy) {
    void* value = ((void*(__fastcall*)(void*, const char*))g->findKey)(list, key);
    int ok = ((int(__fastcall*)(void*, int*))g->readPoint)(value, xy);
    if (ok) moveHudPoint(key, xy);
    return ok;
}
static int __cdecl getPointC(void* list, const char* key, int* xy) {
    void* value = ((void*(__cdecl*)(void*, const char*))g->findKey)(list, key);
    int ok = ((int(__cdecl*)(void*, int*))g->readPoint)(value, xy);
    if (ok) moveHudPoint(key, xy);
    return ok;
}

// The game widens the horizontal field of view in proportion to the screen's shape. Angles do not
// scale like that, and on a wide screen everything would look squashed. Keep what 4:3 shows and
// add picture at the sides instead.
typedef int(__fastcall* PFN_SetFov)(BYTE* node, int, float h, float v);
typedef int(__cdecl* PFN_SetFovC)(BYTE* node, float h, float v);
static void *s_setBase, *s_setZoomed; // the originals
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
static int __fastcall hkSetBase(BYTE* node, int, float h, float v) { int r = ((PFN_SetFov)s_setBase)(node, 0, h, v); if (!r) correctFov(node); return r; }
static int __fastcall hkSetZoomed(BYTE* node, int, float h, float v) { int r = ((PFN_SetFov)s_setZoomed)(node, 0, h, v); if (!r) correctFov(node); return r; }
static int __cdecl hkSetBaseC(BYTE* node, float h, float v) { int r = ((PFN_SetFovC)s_setBase)(node, h, v); if (!r) correctFov(node); return r; }
static int __cdecl hkSetZoomedC(BYTE* node, float h, float v) { int r = ((PFN_SetFovC)s_setZoomed)(node, h, v); if (!r) correctFov(node); return r; }
// The game sets up the main camera before it changes the video mode, so fit it to the new shape.
static void refitCamera() {
    if (!s_setBase) return;
    BYTE* node = ((BYTE*(*)())g->mainCamera)();
    if (!node || !g_win.logicalH || *(int*)(node + 0x34) != 1) return;
    BYTE* cam = *(BYTE**)(node + 0x38);
    if (!cam) return;
    float v = *(float*)(cam + 0xE4); // without zoom
    if (v <= 0) return;
    float h = v * g_win.logicalW / g_win.logicalH;
    if (g->stack) hkSetBaseC(node, h, v); else hkSetBase(node, 0, h, v);
}

static void jumpTo(DWORD at, void* to) {
    BYTE j[5] = { 0xE9 };
    *(DWORD*)(j + 1) = (DWORD)to - (at + 5);
    write(at, j, 5);
}
// Both functions start with a few simple instructions (len bytes) and "jne +0Ch". Copy that with a
// long jump, then hook.
static void* detour(DWORD fn, int len, void* hook) {
    BYTE* t = (BYTE*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return nullptr;
    memcpy(t, (void*)fn, len);
    BYTE* p = t + len;
    DWORD next = fn + len + 2;
    p[0] = 0x0F; p[1] = 0x85; *(DWORD*)(p + 2) = next + 0x0C - (DWORD)(p + 6);
    p[6] = 0xE9; *(DWORD*)(p + 7) = next - (DWORD)(p + 11);
    jumpTo(fn, hook);
    return t;
}

static bool isGame(const Game& k) {
    bool ok = callsTo(k.optionsCall, k.setMode);
    for (DWORD a : k.missionCalls) ok = ok && callsTo(a, k.setMode);
    for (DWORD a : k.menuCalls) ok = ok && callsTo(a, k.setMode);
    return ok;
}
// The game blurs the picture behind the Escape menu in a buffer of fixed size. In MechWarrior 3 it only
// holds 1024x768, so wide missions (and its own larger modes) wrote past the end and crashed.
static bool growPictureBuffer(DWORD bytes) {
    BYTE* p = (BYTE*)g->pictureSize;
    if (p[-1] != 0x68 || *(DWORD*)p != g->pictureBytes) return false;
    if (bytes > g->pictureBytes) write(g->pictureSize, &bytes, 4);
    return true;
}
// Put the menu pointer where the Windows pointer is (fx, fy: 0 to 1 across the picture). The game adds
// the mouse movement to its own position, so leave it a small step to notice when the mouse moved.
void syncMenuPointer(LONG* move, double fx, double fy) {
    if (!g) return;
    int* at = (int*)g->pointer;
    const int* limit = (const int*)g->pointerLimit;
    const float* scale = (const float*)g->pointerScale;
    double f[2] = { fx, fy };
    for (int i = 0; i < 2; i++) {
        if (limit[i] <= 0) continue;
        int want = int(f[i] * limit[i]);
        if (want >= limit[i]) want = limit[i] - 1;
        move[i] = want > at[i] ? 1 : want < at[i] ? -1 : 0;
        at[i] = want - int(move[i] * scale[i]);
    }
}
// Movies follow the sound volume setting, and its default of one half makes them 10 dB quieter: far below
// the music. Play them at twice the volume, which is full loudness at that default (1.0 is the most).
static void raiseMovieVolume() {
    const float twice = 2.0f;
    BYTE* p = (BYTE*)g->movieVolume;
    if (p && p[-1] == 0x68 && *(float*)p == 1.0f) write(g->movieVolume, &twice, 4);
}
static bool wideCodeMatches() {
    bool ok = callsTo(g->findKeyCall, g->findKey) && callsTo(g->readPointCall, g->readPoint);
    for (DWORD a : g->hudCalls) ok = ok && callsTo(a, g->loadHud);
    for (int m = 0; m < 5; m++) for (int i = 0; i < 4; i++) {
        BYTE* p = (BYTE*)g->widths[m][i];
        ok = ok && *(int*)p == kModeSize[m][0] && p[-1] == g->widthOp[i != 0];
    }
    DWORD fov[] = { g->setFov, g->setZoomedFov };
    for (int i = 0; i < 2; i++) {
        int n = g->fovStartLen[i];
        BYTE* p = (BYTE*)fov[i];
        ok = ok && !memcmp(p, g->fovStart[i], n) && p[n] == 0x75 && p[n + 1] == 0x0C;
    }
    return ok;
}

// The unofficial fix for MechWarrior 3 1.2 added code that keeps the ends of HUD lines inside 1024x768. In a
// larger picture it squashes them: right of x = 1023 the triangle on a target became one upright line. Keep
// the protection, but with the size of the picture that is being drawn.
static void __fastcall hudLine(int x1, int y1, int x2, int y2, int color) {
    int right = *(int*)0x8007CC - 1, bottom = *(int*)0x8007D0 - 1;
    ((void(__fastcall*)(int, int, int, int, int))0x562940)(std::min(x1, right), std::min(y1, bottom), std::min(x2, right), std::min(y2, bottom), color);
}
static void fixHudLines() {
    static const BYTE clampY[] = { 0x3D, 0x00, 0x03, 0, 0 }, clampX[] = { 0x3D, 0x00, 0x04, 0, 0 }; // cmp eax, 768 / 1024
    if (g != &kGames[0] || !callsTo(0x5A69AD, 0x5A7575) || !callsTo(0x5A69FB, 0x562940)) return; // not the fixed version
    if (memcmp((void*)0x5A7595, clampY, 5) || memcmp((void*)0x5A75D5, clampX, 5)) return;
    redirectCall(0x5A69AD, (void*)hudLine);
    wlog("HUD lines may use the whole picture");
}

// Mechs slide on slopes of more than about 30 degrees. The games add three of the four pushes that make them
// slide once per frame, whatever the frame time, so at 60 fps they were twice as strong as at 30. Their sizes are
// plain numbers that only the ground code uses: set them from the frame time just before it runs.
struct Slopes {
    DWORD call, step;               // the only call to the ground code, and that code
    DWORD tilt, edge, side;         // pushes per frame: foot tilted too far, toe or heel over an edge, one foot much higher
    DWORD steep, steepness, drop;   // steep ground (the game scales this push itself), how steep that is, how deep an edge is
    float edgePush, steepPush, steepNormal, dropDepth; // the game's own values; tilt is 0.8 and side -1 in both
};
static const Slopes kSlopes[] = { // in the order of kGames
    { 0x4162E7, 0x4765B0, 0x5E58F0, 0x5E5910, 0x5E58C0, 0x5E58B4, 0x5E58B0, 0x5E5914, 1.0f, 30.0f, 0.85f, 3.0f },
    { 0x416D9D, 0x477F90, 0x607A00, 0x607A20, 0x6079D0, 0x6079C4, 0x6079C0, 0x607A24, 0.5f, 20.0f, 0.84f, 3.5f },
};
static const Slopes* s_slopes;
static float s_edgePush;
static float& number(DWORD at) { return *(float*)at; }
static bool __fastcall groundStep(void* self, int, float dt) {
    float k = dt * 30; // as strong as they were at 30 fps: the ground code itself uses 0.0333 s as its shortest step
    number(s_slopes->tilt) = 0.8f * k;
    number(s_slopes->edge) = s_edgePush * k;
    number(s_slopes->side) = -1.0f * k;
    return ((bool(__fastcall*)(void*, int, float))s_slopes->step)(self, 0, dt);
}
static void fixSlopes() {
    const Slopes &s = kSlopes[g - kGames], &gentle = kSlopes[1];
    if (!callsTo(s.call, s.step) || number(s.tilt) != 0.8f || number(s.edge) != s.edgePush || number(s.side) != -1.0f ||
        number(s.steep) != s.steepPush || number(s.steepness) != s.steepNormal || number(s.drop) != s.dropDepth) {
        wlog("unexpected code in the game: slopes are unchanged");
        return;
    }
    s_slopes = &s;
    s_edgePush = cfg.gentleSlopes ? gentle.edgePush : s.edgePush;
    if (cfg.gentleSlopes) { // MechWarrior 3 with the strengths of Pirate's Moon, which are its normal ones there
        number(s.steep) = gentle.steepPush;
        number(s.steepness) = gentle.steepNormal;
        number(s.drop) = gentle.dropDepth;
    }
    redirectCall(s.call, (void*)groundStep);
    wlog("slopes follow the frame time%s", cfg.gentleSlopes ? ", gentle" : "");
}

void findGame() {
    BYTE* exe = (BYTE*)GetModuleHandleA(nullptr);
    auto nt = (IMAGE_NT_HEADERS*)(exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew);
    if (exe == (BYTE*)0x400000 && nt->OptionalHeader.SizeOfImage > 0x200000)
        for (auto& k : kGames) if (isGame(k)) { g = &k; break; }
    wlog("game: %s", g ? g->name : "unknown version");
}
const wchar_t* gameName() { return !g ? nullptr : g == &kGames[0] ? L"MechWarrior 3" : L"MechWarrior 3: Pirate's Moon"; }
bool gameHasMovies() { return g && g->movieVolume; }
void patchGame() {
    if (!g) { wlog("unknown game version: widescreen is off"); return; }
    bool c = g->stack;
    for (DWORD a : g->missionCalls) redirectCall(a, c ? (void*)missionModeC : (void*)missionMode);
    for (DWORD a : g->menuCalls) redirectCall(a, c ? (void*)menuModeC : (void*)menuMode);
    redirectCall(g->optionsCall, c ? (void*)optionsModeC : (void*)optionsMode);
    raiseMovieVolume();
    fixHudLines();
    fixSlopes();
    bool room = growPictureBuffer(1600 * 1200 * 2);
    if (!cfg.widescreen) return;

    if (!room || !wideCodeMatches()) { wlog("unexpected code in the game: widescreen is off"); return; }
    SIZE area = pictureArea();
    double shape = cfg.shape > 0 ? cfg.shape : double(area.cx) / area.cy;
    if (shape < 1.4) { wlog("the picture is not wide: missions stay 4:3"); return; }
    if (shape > 3.6) shape = 3.6;
    DWORD biggest = 1600 * 1200 * 2;
    for (int m = 0; m < 5; m++) {
        int w = int(kModeSize[m][1] * shape / 8 + 0.5) * 8;
        for (DWORD a : g->widths[m]) write(a, &w, 4);
        s_classicW[MODE_800 + m] = kModeSize[m][0];
        s_wideW[MODE_800 + m] = w;
        if (DWORD(w * kModeSize[m][1] * 2) > biggest) biggest = w * kModeSize[m][1] * 2;
    }
    write(g->pictureSize, &biggest, 4);
    for (DWORD a : g->hudCalls) redirectCall(a, (void*)loadHud);
    jumpTo(g->getPoint, c ? (void*)getPointC : (void*)getPoint);
    s_setBase = detour(g->setFov, g->fovStartLen[0], c ? (void*)hkSetBaseC : (void*)hkSetBase);
    s_setZoomed = detour(g->setZoomedFov, g->fovStartLen[1], c ? (void*)hkSetZoomedC : (void*)hkSetZoomed);
    s_wideModes = true;
    wlog("widescreen missions on, shape %.2f:1", shape);
}
