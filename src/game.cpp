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
    DWORD triple, three, slideAt, slide; // far mechs: code that triples the slide, its 3.0, code that finds the slide, offset in a mech
    BYTE reg;                       // register that holds the address of the slide in that code: 0 = eax, 7 = edi
};
static const Slopes kSlopes[] = { // in the order of kGames
    { 0x4162E7, 0x4765B0, 0x5E58F0, 0x5E5910, 0x5E58C0, 0x5E58B4, 0x5E58B0, 0x5E5914, 1.0f, 30.0f, 0.85f, 3.0f,
      0x476D8D, 0x5C375C, 0x476AE0, 0x5A0, 0 },
    { 0x416D9D, 0x477F90, 0x607A00, 0x607A20, 0x6079D0, 0x6079C4, 0x6079C0, 0x607A24, 0.5f, 20.0f, 0.84f, 3.5f,
      0x4786CF, 0x5DFD14, 0x47840E, 0x5C4, 7 },
};
static const Slopes* s_slopes;
static float s_edgePush;
static float& number(DWORD at) { return *(float*)at; }
static float s_slideBefore[3];
static bool __fastcall groundStep(void* self, int, float dt) {
    memcpy(s_slideBefore, *(BYTE**)self + s_slopes->slide, sizeof s_slideBefore);
    float k = dt * 30; // as strong as they were at 30 fps: the ground code itself uses 0.0333 s as its shortest step
    number(s_slopes->tilt) = 0.8f * k;
    number(s_slopes->edge) = s_edgePush * k;
    number(s_slopes->side) = -1.0f * k;
    return ((bool(__fastcall*)(void*, int, float))s_slopes->step)(self, 0, dt);
}
// Mechs more than 800 units away feel the ground with one point instead of seven. To make up for that the games
// triple the slide, but the whole of it and in every frame, so it grew explosively (3, 9, 27...) and could throw
// the mech hundreds of units. Triple only what this frame added.
static void __stdcall tripleNewSlide(float* slide) {
    static bool told;
    if (!told) { told = true; wlog("a far mech slips on steep ground"); }
    for (int i = 0; i < 3; i++) slide[i] = s_slideBefore[i] + 3 * (slide[i] - s_slideBefore[i]);
}
static void fixFarSlide(const Slopes& s) {
    BYTE old[34], *p = old;
    for (BYTE at = 0; at < 12; at += 4) { // fld [reg+at]; fmul [three]; fstp [reg+at]
        BYTE mod = at ? 0x40 : 0;
        *p++ = 0xD9; *p++ = mod | s.reg; if (at) *p++ = at;
        *p++ = 0xD8; *p++ = 0x0D; memcpy(p, &s.three, 4); p += 4;
        *p++ = 0xD9; *p++ = mod | 0x18 | s.reg; if (at) *p++ = at;
    }
    DWORD find = *(DWORD*)(s.slideAt + 2); // "lea eax, [ecx+slide]" or "add ecx, slide"
    if (memcmp((void*)s.triple, old, sizeof old) || find != s.slide) {
        wlog("unexpected code in the game: far mechs are unchanged");
        return;
    }
    // pushad; push reg; call tripleNewSlide; popad; jmp to the end of the old code
    BYTE code[] = { 0x60, BYTE(0x50 | s.reg), 0xE8, 0, 0, 0, 0, 0x61, 0xEB, 0x18 };
    DWORD rel = (DWORD)tripleNewSlide - (s.triple + 7);
    memcpy(code + 3, &rel, 4);
    write(s.triple, code, sizeof code);
    wlog("far mechs no longer speed up explosively on slopes");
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
    fixFarSlide(s);
}

// The games launch the shots of a volley one per frame, and MechWarrior 3 lets each turret look for a target and
// fire only in its own turn, one turret per frame. At 60 fps volleys were twice as dense as at 30 and turrets got
// more shots into a burst. Do both at 30 per second. Below 30 fps nothing changes: one per frame.
static BYTE s_shotNow = 1;      // is this one of the 30 frames per second in which such things happen?
static DWORD s_turn;            // counts them; takes the place of the frame number where turrets and mechs take turns
void fireTick(double now) {
    static double last, before;
    const double step = 1.0 / 30;
    double frame = now - before;
    before = now;
    s_shotNow = now - last + frame / 4 >= step; // the quarter frame: do not miss a turn because a frame came slightly early
    if (!s_shotNow) return;
    s_turn++;
    last += step;
    if (now - last > step) last = now; // slower than 30 fps
}
struct Fire {
    DWORD volley, skip;             // "cmp [esi+left], ebx; jbe skip": does the weapon have shots of a volley left?
    BYTE left;
    DWORD turn, frameNumber;        // "mov eax, [frameNumber]" where a turret checks for its turn; 0 = not needed
};
static const Fire kFire[] = { // in the order of kGames
    { 0x4B2CDF, 0x4B2D41, 0x68, 0x4A70E6, 0x72F338 },
    { 0x4B6BC7, 0x4B6C2C, 0x6C, 0, 0 }, // turrets of Pirate's Moon can fire in any frame
};
static void fixFire() {
    const Fire& f = kFire[g - kGames];
    BYTE old[] = { 0x39, 0x5E, f.left, 0x76, BYTE(f.skip - f.volley - 5) };
    BYTE* turn = (BYTE*)f.turn;
    static const BYTE divide[] = { 0x33, 0xD2, 0xF7, 0xF1 }; // xor edx, edx; div ecx (the number of turrets)
    BYTE* code = (BYTE*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!code || memcmp((void*)f.volley, old, sizeof old) ||
        (turn && (turn[0] != 0xA1 || *(DWORD*)(turn + 1) != f.frameNumber || memcmp(turn + 11, divide, 4)))) {
        wlog("unexpected code in the game: volleys and turrets are unchanged");
        return;
    }
    // cmp byte [s_shotNow], 0; je no; cmp [esi+left], ebx; jbe no; jmp after the old code; no: jmp skip
    BYTE stub[] = { 0x80, 0x3D, 0, 0, 0, 0, 0, 0x74, 0x0A, 0x39, 0x5E, f.left, 0x76, 0x05, 0xE9, 0, 0, 0, 0, 0xE9, 0, 0, 0, 0 };
    DWORD flag = (DWORD)&s_shotNow, yes = f.volley + 5 - (DWORD)(code + 19), no = f.skip - (DWORD)(code + 24);
    memcpy(stub + 2, &flag, 4);
    memcpy(stub + 15, &yes, 4);
    memcpy(stub + 20, &no, 4);
    memcpy(code, stub, sizeof stub);
    BYTE jump[5] = { 0xE9 };
    DWORD rel = (DWORD)code - (f.volley + 5);
    memcpy(jump + 1, &rel, 4);
    write(f.volley, jump, sizeof jump);
    if (turn) {
        DWORD at = (DWORD)&s_turn;
        write(f.turn + 1, &at, 4);
    }
    wlog("volleys%s follow the time", turn ? " and turrets" : "");
}

// Two more things computer pilots do per frame, enemies and lancemates alike. Mechs take turns updating their
// sensors, one per frame; and a pilot who is about to overrun his target walks straight on for 8 frames.
struct Pilots {
    DWORD sensors, frameNumber;     // "mov eax, [frameNumber]" where the sensors check whose turn it is
    DWORD straight[2];              // "dec word [esi+2Ch]; fstp [esi+20h]": one of the 8 frames is over
};
static const Pilots kPilots[] = { // in the order of kGames
    { 0x4E6493, 0x72F338, { 0x4CC783, 0x4CC795 } },
    { 0x4F8283, 0x8C4B60, { 0x4D803D, 0x4D804F } },
};
static void fixPilots() {
    const Pilots& p = kPilots[g - kGames];
    static const BYTE old[] = { 0x66, 0xFF, 0x4E, 0x2C, 0xD9, 0x5E, 0x20 };
    BYTE* sensors = (BYTE*)p.sensors;
    // cmp byte [s_shotNow], 0; je +4; dec word [esi+2Ch]; fstp [esi+20h]; ret
    BYTE stub[] = { 0x80, 0x3D, 0, 0, 0, 0, 0, 0x74, 0x04, 0x66, 0xFF, 0x4E, 0x2C, 0xD9, 0x5E, 0x20, 0xC3 };
    BYTE* code = (BYTE*)VirtualAlloc(nullptr, sizeof stub, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!code || sensors[0] != 0xA1 || *(DWORD*)(sensors + 1) != p.frameNumber ||
        memcmp((void*)p.straight[0], old, sizeof old) || memcmp((void*)p.straight[1], old, sizeof old)) {
        wlog("unexpected code in the game: computer pilots are unchanged");
        return;
    }
    DWORD flag = (DWORD)&s_shotNow, turn = (DWORD)&s_turn;
    memcpy(stub + 2, &flag, 4);
    memcpy(code, stub, sizeof stub);
    for (DWORD at : p.straight) {
        BYTE call[sizeof old] = { 0xE8, 0, 0, 0, 0, 0x66, 0x90 }; // call the stub; 2-byte nop
        DWORD rel = (DWORD)code - (at + 5);
        memcpy(call + 1, &rel, 4);
        write(at, call, sizeof call);
    }
    write(p.sensors + 1, &turn, 4);
    wlog("sensors and steering of computer pilots follow the time");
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
// Both games look for a file on their CD when they start. Has that been taken out of this copy? Only looks.
bool gameAsksForCd() {
    if (!g) return true; // unknown version, so assume the original behaviour
    if (g == &kGames[0]) // where the search ends: a jump that is always taken means "found"
        return callsTo(0x482F9C, 0x575D40) && *(BYTE*)0x482FA3 == 0x75 && *(BYTE*)0x575DE2 != 0xEB;
    return callsTo(0x4854F6, 0x5967C0) && *(BYTE*)0x485503 == 0x75;
}
void patchGame() {
    if (!g) { wlog("unknown game version: widescreen is off"); return; }
    bool c = g->stack;
    for (DWORD a : g->missionCalls) redirectCall(a, c ? (void*)missionModeC : (void*)missionMode);
    for (DWORD a : g->menuCalls) redirectCall(a, c ? (void*)menuModeC : (void*)menuMode);
    redirectCall(g->optionsCall, c ? (void*)optionsModeC : (void*)optionsMode);
    raiseMovieVolume();
    fixHudLines();
    fixSlopes();
    fixFire();
    fixPilots();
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
