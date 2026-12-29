// MW3 wrapper: DirectDraw4 / Direct3D3 (DirectX 6) on OpenGL, plus clock and input fixes.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define DIRECTDRAW_VERSION 0x0600
#define DIRECT3D_VERSION 0x0600
#define CINTERFACE_NOT_USED
#include <windows.h>
#include <mmsystem.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdint.h>
#include <vector>

struct Config {
    double maxFps = 60.0;     // 0 = unlimited (not recommended, see readme)
    int vsync = 0;
    int renderScale = 0;      // 0 = auto (match monitor), otherwise 1..8
    int stretch = 0;          // 0 = keep the picture's shape, 1 = fill the window
    int displayMode = 0;      // DM_*
    int widescreen = 1;       // missions use the monitor's shape instead of 4:3
    int mipmaps = 1;
    int anisotropy = 8;
    int fixClock = 1;
    int gentleSlopes = 0;     // MechWarrior 3: mechs slide less on steep ground, as in Pirate's Moon
    int confineMouse = 1;
    int shotSeconds = 0;      // debug: dump the front buffer every N seconds
    int music = 1;            // play CD music from the "music" folder, if there is one
    int log = 1;
    int launcher = 1;         // show the launcher before the game
    int windowW = 0, windowH = 0; // size of the picture in windowed mode, 0 = fit the screen
    double shape = 0;         // width / height of missions, 0 = match the screen or window
};
enum { DM_BORDERLESS, DM_FULLSCREEN, DM_WINDOWED };
extern Config cfg;
extern HMODULE g_self;
struct Shape { const wchar_t *name, *label; double value; };
enum { kShapeCount = 6 };
extern const Shape kShapes[kShapeCount]; // the choices; the second is the original 4:3
extern char g_dir[MAX_PATH]; // folder of the DLL, with trailing backslash

void wlog(const char* fmt, ...);
#define LOG_ONCE(...) do { static bool once_; if (!once_) { once_ = true; wlog(__VA_ARGS__); } } while (0)

// ---- hooks.cpp: clock, cursor, input -------------------------------------------------
void installHooks();
double nowSeconds();
void frameLimit();
void fireTick(double now);  // game.cpp: once per picture, paces volleys and turrets
void stayResponsive();

// ---- window handling (hooks.cpp) -----------------------------------------------------
struct WindowState {
    HWND hwnd = nullptr;
    int logicalW = 640, logicalH = 480; // resolution the game believes is set
    int clientW = 0, clientH = 0;       // real client size in pixels, without the row below
    int hiddenRows = 0;                 // borderless: rows of the window below the screen edge
    RECT view = {};                     // where the game image sits inside the client area
};
extern WindowState g_win;
extern RECT g_windowRect;   // last position in windowed mode, empty = none
extern HMONITOR g_monitor;  // screen to start on, null = where the game opens its window
SIZE pictureArea();         // size of the area the game will be shown in
void attachWindow(HWND h);
void setLogicalMode(int w, int h);
void computeView();
bool patchImport(HMODULE mod, const char* name, void* fn);

// ---- game.cpp: changes to Mech3.exe in memory (the file is never touched) ------------
void findGame();
const wchar_t* gameName(); // null = unknown version
bool gameHasMovies();
bool gameAsksForCd();       // false = its check for the CD is known to be off
void patchGame();
void syncMenuPointer(LONG* move, double fx, double fy);
extern bool g_inMission;

// ---- music.cpp: CD music from files ---------------------------------------------------
void installMusic(HMODULE exe);
void musicBackground(bool on);

// ---- gl.cpp --------------------------------------------------------------------------
enum PixFmt { PF_565, PF_1555, PF_4444, PF_Z };

struct RenderTarget {              // GPU copy of the primary or a back buffer
    unsigned fbo = 0, color = 0, depth = 0;
    int w = 0, h = 0, scale = 1;   // w,h are logical
};

struct TLVert { float x, y, z, rhw; uint32_t diffuse, specular; float u, v; };

struct GlState {
    unsigned texture = 0;          // GL name, 0 = untextured
    int colorOp = D3DTOP_MODULATE, colorArg1 = D3DTA_TEXTURE, colorArg2 = D3DTA_DIFFUSE;
    int alphaOp = D3DTOP_SELECTARG1, alphaArg1 = D3DTA_TEXTURE, alphaArg2 = D3DTA_DIFFUSE;
    int addressU = D3DTADDRESS_WRAP, addressV = D3DTADDRESS_WRAP;
    int linear = 0;
    int zEnable = 1, zWrite = 1, zFunc = D3DCMP_LESSEQUAL;
    int blend = 0, src = D3DBLEND_ONE, dst = D3DBLEND_ZERO;
    int cull = D3DCULL_CCW, flat = 0, fill = D3DFILL_SOLID;
    int fog = 0; uint32_t fogColor = 0;
    int specular = 0;
    int alphaTest = 0, alphaFunc = D3DCMP_ALWAYS, alphaRef = 0;
    RECT clip = {};                // draw only inside this, empty = everywhere
};

bool glReady();
bool glInit(HWND h);
bool glSameThread();
int  glPickScale(int w, int h);
void rtCreate(RenderTarget& rt, int w, int h);
void rtDestroy(RenderTarget& rt);
void rtClearColor(RenderTarget& rt, const RECT* r, uint16_t c565);
void rtClearDepth(RenderTarget& rt, const RECT* r, float z);
void rtReadback(RenderTarget& rt, uint8_t* bits, int pitch);
// Draws CPU pixels into the target. If 'before' is given only pixels that differ are drawn;
// if 'key' >= 0 pixels equal to it are skipped.
void rtDrawPixels(RenderTarget& rt, const RECT& dst, const uint8_t* bits, int pitch, const RECT& src,
                  PixFmt fmt, const uint8_t* before, int key);
void rtBlit(RenderTarget& dst, const RECT& dr, RenderTarget& src, const RECT& sr);
void rtPresent(RenderTarget& rt);
void glDraw(RenderTarget& rt, const GlState& s, D3DPRIMITIVETYPE type, const TLVert* v, int n);
void glFlushBatch();
void texUpload(unsigned& id, int w, int h, const uint8_t* bits, int pitch, PixFmt fmt);
void texDelete(unsigned& id);

// ---- ddraw.cpp -----------------------------------------------------------------------
void presentIfPending();
void presentAgain();             // redraw the last frame, e.g. after a resize
