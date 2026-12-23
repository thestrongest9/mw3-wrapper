// Drives ddraw.dll the way the game does and checks pixels. Run: smoke.exe <path to ddraw.dll>
#define DIRECTDRAW_VERSION 0x0600
#define DIRECT3D_VERSION 0x0600
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdio.h>
static int fails;
static void check(const char* n, unsigned got, unsigned want) {
    bool ok = got == want; if (!ok) fails++;
    printf("%s %-34s got %04X want %04X\n", ok ? "ok  " : "FAIL", n, got, want);
}
static IDirectDraw4* dd; static IDirectDrawSurface4 *prim, *back; static IDirect3DDevice3* dev;
static unsigned px(IDirectDrawSurface4* s, int x, int y) {
    DDSURFACEDESC2 d = { sizeof d }; if (s->Lock(0, &d, DDLOCK_READONLY, 0)) return 0xBAD;
    unsigned v = *(WORD*)((BYTE*)d.lpSurface + y * d.lPitch + x * 2); s->Unlock(0); return v;
}
static IDirect3DTexture2* tex(WORD left, WORD right) { // 8x8, two colours
    DDSURFACEDESC2 d = { sizeof d }; d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT; d.dwWidth = d.dwHeight = 8;
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE; d.ddpfPixelFormat = { sizeof(DDPIXELFORMAT), DDPF_RGB, 0, 16, 0xF800, 0x7E0, 0x1F };
    IDirectDrawSurface4* s; if (dd->CreateSurface(&d, &s, 0)) return 0;
    s->Lock(0, &d, 0, 0); for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) ((WORD*)((BYTE*)d.lpSurface + y * d.lPitch))[x] = x < 4 ? left : right; s->Unlock(0);
    IDirect3DTexture2* t = 0; s->QueryInterface(IID_IDirect3DTexture2, (void**)&t); return t;
}
struct V2 { float x, y, z, w; DWORD c, s; float uv[2][2]; };
int main(int, char** a) {
    auto create = (HRESULT(WINAPI*)(GUID*, IDirectDraw**, IUnknown*))GetProcAddress(LoadLibraryA(a[1]), "DirectDrawCreate");
    HWND h = CreateWindowA("STATIC", "smoke", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, 0, 0, 0, 0);
    IDirectDraw* d1; create(0, &d1, 0); d1->QueryInterface(IID_IDirectDraw4, (void**)&dd);
    dd->SetCooperativeLevel(h, 0x13); dd->SetDisplayMode(640, 480, 16, 0, 0);
    DDSURFACEDESC2 d = { sizeof d }; d.dwFlags = 0x21; d.ddsCaps.dwCaps = 0x2218; d.dwBackBufferCount = 1; dd->CreateSurface(&d, &prim, 0);
    DDSCAPS2 c = { DDSCAPS_BACKBUFFER }; prim->GetAttachedSurface(&c, &back);
    IDirect3D3* d3; dd->QueryInterface(IID_IDirect3D3, (void**)&d3); d3->CreateDevice(IID_IDirect3DHALDevice, back, &dev, 0);
    DDBLTFX fx = { sizeof fx }; fx.dwFillColor = 0x001F; back->Blt(0, 0, 0, DDBLT_COLORFILL, &fx);
    check("colour fill", px(back, 320, 240), 0x001F);
    fx.dwFillDepth = 0; back->Blt(0, 0, 0, DDBLT_DEPTHFILL, &fx);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, 1); dev->SetRenderState(D3DRENDERSTATE_ZFUNC, 7);
    V2 q[4]; float X[] = { 100, 300, 300, 100 }, Y[] = { 100, 100, 300, 300 };
    for (int i = 0; i < 4; i++) q[i] = { X[i], Y[i], .5f, 1, 0xFFFFFFFF, 0xFF000000, { { .1f, .5f }, { .9f, .5f } } }; // set 0 -> left texel, set 1 -> right
    IDirect3DTexture2 *base = tex(0xFFFF, 0x0000), *light = tex(0x0000, 0xF800);
    dev->BeginScene(); dev->SetTexture(0, base);
    HRESULT hr = dev->DrawPrimitive(D3DPT_TRIANGLEFAN, 0x2C4, q, 4, 0x18); dev->EndScene();
    check("two-UV draw accepted", hr, 0); check("base pass uses UV set 0", px(back, 200, 200), 0xFFFF); check("outside untouched", px(back, 50, 50), 0x001F);
    dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, 1); dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_ZERO); dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_SRCCOLOR);
    dev->SetTexture(0, light); dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 1);
    dev->DrawPrimitive(D3DPT_TRIANGLEFAN, 0x2C4, q, 4, 0x18); dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0); dev->EndScene();
    check("light pass uses UV set 1", px(back, 200, 200), 0xF800);
    dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, 0); dev->SetTexture(0, base);
    for (auto& v : q) v.z = .2f; dev->DrawPrimitive(D3DPT_TRIANGLEFAN, 0x2C4, q, 4, 0x18);
    check("farther polygon hidden by Z", px(back, 200, 200), 0xF800);
    DDSURFACEDESC2 l = { sizeof l }; back->Lock(0, &l, 0, 0); ((WORD*)((BYTE*)l.lpSurface + 10 * l.lPitch))[10] = 0x07E0; back->Unlock(0);
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); prim->Flip(0, 1);
    check("locked pixel reaches front", px(prim, 10, 10), 0x07E0); check("3D reaches front", px(prim, 200, 200), 0xF800);
    QueryPerformanceCounter(&t0); for (int i = 0; i < 120; i++) prim->Flip(0, 1); QueryPerformanceCounter(&t1);
    double fps = 120.0 * f.QuadPart / (t1.QuadPart - t0.QuadPart); printf("%s frame limiter %.2f fps\n", fps > 59 && fps < 61 ? "ok  " : (fails++, "FAIL"), fps);
    printf("%d failure(s)\n", fails); return fails;
}
