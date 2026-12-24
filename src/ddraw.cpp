// DirectDraw 1/2/4 and Direct3D3 objects, covering what MechWarrior 3 calls.
#include "common.h"
#include <stdio.h>
#include <string.h>

#define STUB(name) { LOG_ONCE("unimplemented: " name); return DDERR_UNSUPPORTED; }
#define PRESENT_OK(name) { LOG_ONCE("ignored: " name); return DD_OK; }
typedef HRESULT H;
#define M STDMETHODCALLTYPE

static void fillPF(DDPIXELFORMAT& p, PixFmt f) {
    memset(&p, 0, sizeof p);
    p.dwSize = sizeof p;
    if (f == PF_Z) { p.dwFlags = DDPF_ZBUFFER; p.dwZBufferBitDepth = 16; p.dwZBitMask = 0xFFFF; return; }
    p.dwFlags = DDPF_RGB; p.dwRGBBitCount = 16;
    if (f == PF_565) { p.dwRBitMask = 0xF800; p.dwGBitMask = 0x7E0; p.dwBBitMask = 0x1F; }
    else if (f == PF_1555) { p.dwFlags |= DDPF_ALPHAPIXELS; p.dwRBitMask = 0x7C00; p.dwGBitMask = 0x3E0; p.dwBBitMask = 0x1F; p.dwRGBAlphaBitMask = 0x8000; }
    else { p.dwFlags |= DDPF_ALPHAPIXELS; p.dwRBitMask = 0xF00; p.dwGBitMask = 0xF0; p.dwBBitMask = 0xF; p.dwRGBAlphaBitMask = 0xF000; }
}
static PixFmt parsePF(const DDPIXELFORMAT& p) {
    if (p.dwFlags & DDPF_ZBUFFER) return PF_Z;
    if (!(p.dwFlags & DDPF_RGB) || p.dwRGBBitCount != 16)
        wlog("unexpected pixel format flags %lX bits %lu", p.dwFlags, p.dwRGBBitCount);
    if (p.dwGBitMask == 0x3E0) return PF_1555;
    if (p.dwGBitMask == 0xF0) return PF_4444;
    return PF_565;
}

struct Surface;
static Surface* g_primary;
static bool g_pending;
static double g_lastPresent;

struct Texture : IDirect3DTexture2 {
    Surface* s;
    H M QueryInterface(REFIID i, void** o);
    ULONG M AddRef(); ULONG M Release();
    H M GetHandle(LPDIRECT3DDEVICE2, LPD3DTEXTUREHANDLE) STUB("Texture::GetHandle")
    H M PaletteChanged(DWORD, DWORD) { return DD_OK; }
    H M Load(LPDIRECT3DTEXTURE2 src);
};

struct Surface : IDirectDrawSurface4 {
    LONG ref = 1;
    int w, h, pitch;
    PixFmt fmt;
    DDSCAPS2 caps = {};
    // The games draw some HUD lines one row past the bottom edge, which was harmless in video memory.
    // So the pixels have spare rows above and below them; px() is the first real row.
    enum { SPARE = 16 };
    std::vector<uint8_t> bits, before;
    Texture tex;
    Surface* back = nullptr;      // flip chain (owned) or attached Z buffer
    Surface* zbuf = nullptr;
    unsigned glTex = 0; bool texDirty = true;
    RenderTarget rt; bool cpuValid = true;
    bool isTarget, isPrimary, locked = false, lockWrites = false;
    uint16_t colorKey = 0;
    HDC dc = nullptr; HBITMAP dib = nullptr, dibOld = nullptr; void* dibBits = nullptr;

    Surface(int w_, int h_, PixFmt f, const DDSCAPS2& c) : w(w_), h(h_), fmt(f), caps(c) {
        tex.s = this;
        pitch = (w * 2 + 7) & ~7;
        isPrimary = (c.dwCaps & DDSCAPS_PRIMARYSURFACE) != 0;
        isTarget = f != PF_Z && !(c.dwCaps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_TEXTURE)) &&
                   (c.dwCaps & (DDSCAPS_PRIMARYSURFACE | DDSCAPS_BACKBUFFER | DDSCAPS_3DDEVICE));
        if (f != PF_Z) bits.resize(pitch * (h + 2 * SPARE));
    }
    uint8_t* px() { return bits.data() + SPARE * pitch; }
    const uint8_t* px() const { return bits.data() + SPARE * pitch; }
    ~Surface() {
        if (g_primary == this) { g_primary = nullptr; g_pending = false; }
        if (glReady()) { texDelete(glTex); rtDestroy(rt); }
        if (back) back->Release();
        if (zbuf) zbuf->Release();
    }
    // The GPU copy is made on first use because the game probes DirectDraw without a window.
    bool gpu() {
        if (!isTarget || !glReady()) return false;
        if (!rt.fbo) {
            rtCreate(rt, w, h);
            if (cpuValid) rtDrawPixels(rt, { 0, 0, w, h }, px(), pitch, { 0, 0, w, h }, fmt, nullptr, -1);
        }
        return true;
    }
    void toCpu() {
        if (cpuValid || !rt.fbo) return;
        rtReadback(rt, px(), pitch);
        cpuValid = true;
    }
    unsigned glTexture() {
        if (texDirty) { texUpload(glTex, w, h, px(), pitch, fmt); texDirty = false; }
        return glTex;
    }
    void changed() { texDirty = true; if (isPrimary) { g_pending = true; presentThrottled(); } }
    static void presentThrottled() { if (nowSeconds() - g_lastPresent > 1.0 / 60) presentIfPending(); }

    H M QueryInterface(REFIID i, void** o) {
        if (!o) return E_POINTER;
        *o = nullptr;
        if (i == IID_IUnknown || i == IID_IDirectDrawSurface || i == IID_IDirectDrawSurface2 || i == IID_IDirectDrawSurface3 || i == IID_IDirectDrawSurface4)
            *o = static_cast<IDirectDrawSurface4*>(this); // older versions are prefixes of this vtable
        else if (i == IID_IDirect3DTexture2) *o = &tex;
        else { wlog("Surface::QueryInterface %08lX unsupported", i.Data1); return E_NOINTERFACE; }
        AddRef();
        return DD_OK;
    }
    ULONG M AddRef() { return InterlockedIncrement(&ref); }
    ULONG M Release() { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return r; }

    H M AddAttachedSurface(LPDIRECTDRAWSURFACE4 p) {
        Surface* z = static_cast<Surface*>(p);
        z->AddRef();
        if (zbuf) zbuf->Release();
        zbuf = z;
        return DD_OK;
    }
    H M DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE4) { if (zbuf) { zbuf->Release(); zbuf = nullptr; } return DD_OK; }
    H M GetAttachedSurface(LPDDSCAPS2 c, LPDIRECTDRAWSURFACE4* o) {
        Surface* r = (c->dwCaps & DDSCAPS_ZBUFFER) ? zbuf : (c->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP)) ? back : nullptr;
        *o = r;
        if (!r) return DDERR_NOTFOUND;
        r->AddRef();
        return DD_OK;
    }
    H M EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK2) { return DD_OK; }

    bool clip(RECT& r) const { return r.left >= 0 && r.top >= 0 && r.right <= w && r.bottom <= h && r.left < r.right && r.top < r.bottom; }

    H M Blt(LPRECT drp, LPDIRECTDRAWSURFACE4 sp, LPRECT srp, DWORD fl, LPDDBLTFX fx) {
        RECT dr = drp ? *drp : RECT{ 0, 0, w, h };
        if (fl & DDBLT_DEPTHFILL) return depthFill(drp ? &dr : nullptr, fx->dwFillDepth / 65535.f);
        if (fl & DDBLT_COLORFILL) {
            IntersectRect(&dr, &dr, &whole());
            if (IsRectEmpty(&dr)) return DD_OK;
            if (gpu()) { rtClearColor(rt, &dr, (uint16_t)fx->dwFillColor); cpuValid = false; }
            else for (int y = dr.top; y < dr.bottom; y++) {
                uint16_t* d = (uint16_t*)(px() + y * pitch);
                for (int x = dr.left; x < dr.right; x++) d[x] = (uint16_t)fx->dwFillColor;
            }
            changed();
            return DD_OK;
        }
        Surface* s = static_cast<Surface*>(sp);
        if (!s) { wlog("Blt without source, flags %lX", fl); return DDERR_INVALIDPARAMS; }
        RECT sr = srp ? *srp : RECT{ 0, 0, s->w, s->h };
        if (!clipPair(dr, sr, *s)) return DD_OK;
        int key = (fl & DDBLT_KEYSRC) ? s->colorKey : (fl & DDBLT_KEYSRCOVERRIDE) ? (int)fx->ddckSrcColorkey.dwColorSpaceLowValue : -1;
        if (gpu()) {
            if (key < 0 && s != this && s->gpu()) rtBlit(rt, dr, s->rt, sr);
            else { s->toCpu(); rtDrawPixels(rt, dr, s->px(), s->pitch, sr, s->fmt, nullptr, key); }
            cpuValid = false;
        } else { s->toCpu(); cpuBlt(dr, *s, sr, key); }
        changed();
        return DD_OK;
    }
    const RECT& whole() { static RECT r; r = { 0, 0, w, h }; return r; }
    // Clip the destination and shrink the source to match.
    bool clipPair(RECT& d, RECT& s, const Surface& src) const {
        double dw = d.right - d.left, dh = d.bottom - d.top, sw = s.right - s.left, sh = s.bottom - s.top;
        if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return false;
        double fx = sw / dw, fy = sh / dh;
        auto cut = [](LONG& a, LONG& b, double f, LONG lo, bool low) { if (low ? a < lo : a > lo) { b += LONG((lo - a) * f); a = lo; } };
        cut(d.left, s.left, fx, 0, true); cut(d.top, s.top, fy, 0, true);
        cut(d.right, s.right, fx, w, false); cut(d.bottom, s.bottom, fy, h, false);
        cut(s.left, d.left, 1 / fx, 0, true); cut(s.top, d.top, 1 / fy, 0, true);
        cut(s.right, d.right, 1 / fx, src.w, false); cut(s.bottom, d.bottom, 1 / fy, src.h, false);
        return d.left < d.right && d.top < d.bottom && s.left < s.right && s.top < s.bottom;
    }
    void cpuBlt(const RECT& d, Surface& s, const RECT& r, int key) {
        int dw = d.right - d.left, dh = d.bottom - d.top, sw = r.right - r.left, sh = r.bottom - r.top;
        bool plain = dw == sw && dh == sh && key < 0;
        bool up = &s == this && d.top > r.top; // overlapping scroll
        for (int i = 0; i < dh; i++) {
            int y = up ? dh - 1 - i : i;
            uint16_t* o = (uint16_t*)(px() + (d.top + y) * pitch) + d.left;
            const uint16_t* n = (const uint16_t*)(s.px() + (r.top + y * sh / dh) * s.pitch) + r.left;
            if (plain) { memmove(o, n, dw * 2); continue; }
            for (int x = 0; x < dw; x++) { uint16_t p = n[x * sw / dw]; if (key < 0 || p != key) o[x] = p; }
        }
    }
    static Surface* s_target;     // surface the Direct3D device renders to
    H depthFill(const RECT* r, float z) {
        if (s_target && s_target->gpu()) rtClearDepth(s_target->rt, r, z);
        return DD_OK;
    }
    H M BltBatch(LPDDBLTBATCH, DWORD, DWORD) STUB("BltBatch")
    H M BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE4 s, LPRECT sr, DWORD f) {
        Surface* q = static_cast<Surface*>(s);
        RECT r = sr ? *sr : RECT{ 0, 0, q->w, q->h };
        RECT d = { (LONG)x, (LONG)y, (LONG)x + r.right - r.left, (LONG)y + r.bottom - r.top };
        return Blt(&d, s, &r, (f & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0, nullptr);
    }
    H M Flip(LPDIRECTDRAWSURFACE4, DWORD) {
        if (!back) return DDERR_NOTFLIPPABLE;
        if (gpu() && back->gpu()) std::swap(rt, back->rt);
        bits.swap(back->bits);
        std::swap(cpuValid, back->cpuValid);
        // Depth lives with the colour buffer here, but D3D has one Z buffer: the game clears it every frame.
        g_pending = true;
        frameLimit();
        presentIfPending();
        stayResponsive();
        return DD_OK;
    }
    H M GetBltStatus(DWORD) { return DD_OK; }
    H M GetFlipStatus(DWORD) { return DD_OK; }
    H M GetCaps(LPDDSCAPS2 c) { *c = caps; return DD_OK; }
    H M GetClipper(LPDIRECTDRAWCLIPPER*) { return DDERR_NOCLIPPERATTACHED; }
    H M SetClipper(LPDIRECTDRAWCLIPPER) { return DD_OK; } // the game owns the whole screen
    H M GetColorKey(DWORD, LPDDCOLORKEY k) { k->dwColorSpaceLowValue = k->dwColorSpaceHighValue = colorKey; return DD_OK; }
    H M SetColorKey(DWORD, LPDDCOLORKEY k) { if (k) colorKey = (uint16_t)k->dwColorSpaceLowValue; return DD_OK; }

    H M GetDC(HDC* o) {
        if (dc) return DDERR_DCALREADYCREATED;
        toCpu();
        struct { BITMAPINFOHEADER h; DWORD m[3]; } bi = { { sizeof(BITMAPINFOHEADER), pitch / 2, -h, 1, 16, BI_BITFIELDS } };
        DDPIXELFORMAT p; fillPF(p, fmt);
        bi.m[0] = p.dwRBitMask; bi.m[1] = p.dwGBitMask; bi.m[2] = p.dwBBitMask;
        dc = CreateCompatibleDC(nullptr);
        dib = CreateDIBSection(dc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
        if (!dib) { DeleteDC(dc); dc = nullptr; return DDERR_GENERIC; }
        dibOld = (HBITMAP)SelectObject(dc, dib);
        memcpy(dibBits, px(), pitch * h);
        before = bits;
        *o = dc;
        return DD_OK;
    }
    H M ReleaseDC(HDC) {
        if (!dc) return DDERR_NODC;
        GdiFlush();
        memcpy(px(), dibBits, pitch * h);
        SelectObject(dc, dibOld); DeleteObject(dib); DeleteDC(dc);
        dc = nullptr; dib = nullptr;
        writeBack();
        return DD_OK;
    }
    // Send only what the CPU touched, so sharp upscaled 3D underneath is not replaced by its
    // low-resolution readback.
    void writeBack() {
        if (gpu()) rtDrawPixels(rt, { 0, 0, w, h }, px(), pitch, { 0, 0, w, h }, fmt, before.data() + SPARE * pitch, -1);
        changed();
    }
    void fillDesc(DDSURFACEDESC2* d) {
        DWORD size = d->dwSize;
        if (size != sizeof(DDSURFACEDESC) && size != sizeof(DDSURFACEDESC2)) size = sizeof(DDSURFACEDESC2);
        memset(d, 0, size);
        d->dwSize = size;
        d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
        d->dwWidth = w; d->dwHeight = h; d->lPitch = pitch;
        fillPF(d->ddpfPixelFormat, fmt);
        d->ddsCaps.dwCaps = caps.dwCaps;
    }
    H M GetSurfaceDesc(LPDDSURFACEDESC2 d) { fillDesc(d); return DD_OK; }
    H M GetPixelFormat(LPDDPIXELFORMAT p) { fillPF(*p, fmt); return DD_OK; }
    H M IsLost() { return DD_OK; }
    H M Restore() { return DD_OK; }
    H M Lock(LPRECT r, LPDDSURFACEDESC2 d, DWORD f, HANDLE) {
        if (fmt == PF_Z) { LOG_ONCE("Z buffer lock refused"); return DDERR_CANTLOCKSURFACE; }
        if (locked) return DDERR_SURFACEBUSY;
        toCpu();
        lockWrites = !(f & DDLOCK_READONLY);
        if (lockWrites && isTarget) before = bits;
        fillDesc(d);
        d->lpSurface = px() + (r ? r->top * pitch + r->left * 2 : 0);
        d->dwFlags |= DDSD_LPSURFACE;
        locked = true;
        return DD_OK;
    }
    H M Unlock(LPRECT) {
        if (!locked) return DDERR_NOTLOCKED;
        locked = false;
        if (!lockWrites) return DD_OK;
        if (isTarget) writeBack(); else changed();
        return DD_OK;
    }
    H M GetPalette(LPDIRECTDRAWPALETTE*) { return DDERR_NOPALETTEATTACHED; }
    H M SetPalette(LPDIRECTDRAWPALETTE) PRESENT_OK("Surface::SetPalette")
    H M AddOverlayDirtyRect(LPRECT) STUB("AddOverlayDirtyRect")
    H M EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK2) STUB("EnumOverlayZOrders")
    H M GetOverlayPosition(LPLONG, LPLONG) STUB("GetOverlayPosition")
    H M SetOverlayPosition(LONG, LONG) STUB("SetOverlayPosition")
    H M UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE4, LPRECT, DWORD, LPDDOVERLAYFX) STUB("UpdateOverlay")
    H M UpdateOverlayDisplay(DWORD) STUB("UpdateOverlayDisplay")
    H M UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE4) STUB("UpdateOverlayZOrder")
    H M Initialize(LPDIRECTDRAW, LPDDSURFACEDESC2) { return DDERR_ALREADYINITIALIZED; }
    H M GetDDInterface(LPVOID*) STUB("GetDDInterface")
    H M PageLock(DWORD) { return DD_OK; }
    H M PageUnlock(DWORD) { return DD_OK; }
    H M SetSurfaceDesc(LPDDSURFACEDESC2, DWORD) STUB("SetSurfaceDesc")
    H M SetPrivateData(REFGUID, LPVOID, DWORD, DWORD) STUB("SetPrivateData")
    H M GetPrivateData(REFGUID, LPVOID, LPDWORD) STUB("GetPrivateData")
    H M FreePrivateData(REFGUID) STUB("FreePrivateData")
    H M GetUniquenessValue(LPDWORD) STUB("GetUniquenessValue")
    H M ChangeUniquenessValue() STUB("ChangeUniquenessValue")
};
Surface* Surface::s_target;

H M Texture::QueryInterface(REFIID i, void** o) { return s->QueryInterface(i, o); }
ULONG M Texture::AddRef() { return s->AddRef(); }
ULONG M Texture::Release() { return s->Release(); }
H M Texture::Load(LPDIRECT3DTEXTURE2 p) {
    Surface* q = static_cast<Texture*>(p)->s;
    if (q->w != s->w || q->h != s->h || q->fmt != s->fmt) { wlog("texture Load size/format mismatch"); return D3DERR_TEXTURE_LOAD_FAILED; }
    s->bits = q->bits;
    s->texDirty = true;
    return DD_OK;
}

void presentIfPending() {
    if (!g_pending || !g_primary || !glReady() || !glSameThread() || !g_primary->gpu()) return;
    g_pending = false;
    g_lastPresent = nowSeconds();
    rtPresent(g_primary->rt);
    static int frames; static double t0;
    frames++;
    double dt = g_lastPresent - t0;
    if (dt >= 10) { wlog("%.1f presents/s", frames / dt); frames = 0; t0 = g_lastPresent; }
}

void presentAgain() {
    if (!g_primary || !glReady() || !glSameThread() || !g_primary->rt.fbo) return;
    rtPresent(g_primary->rt);
}

// ---- small objects ----
template <class I> struct Ref : I {
    LONG ref = 1;
    virtual ~Ref() {}
    H M QueryInterface(REFIID i, void** o) { if (i == IID_IUnknown) { *o = this; this->AddRef(); return DD_OK; } *o = nullptr; return E_NOINTERFACE; }
    ULONG M AddRef() { return InterlockedIncrement(&ref); }
    ULONG M Release() { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return r; }
};
struct Clipper : Ref<IDirectDrawClipper> {
    HWND hwnd = nullptr;
    H M GetClipList(LPRECT, LPRGNDATA, LPDWORD) STUB("GetClipList")
    H M GetHWnd(HWND* h) { *h = hwnd; return DD_OK; }
    H M Initialize(LPDIRECTDRAW, DWORD) { return DD_OK; }
    H M IsClipListChanged(BOOL* b) { *b = FALSE; return DD_OK; }
    H M SetClipList(LPRGNDATA, DWORD) { return DD_OK; }
    H M SetHWnd(DWORD, HWND h) { hwnd = h; return DD_OK; }
};
struct Palette : Ref<IDirectDrawPalette> {
    PALETTEENTRY e[256] = {};
    H M GetCaps(LPDWORD c) { *c = DDPCAPS_8BIT; return DD_OK; }
    H M GetEntries(DWORD, DWORD b, DWORD n, LPPALETTEENTRY p) { for (DWORD i = 0; i < n && b + i < 256; i++) p[i] = e[b + i]; return DD_OK; }
    H M Initialize(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) { return DD_OK; }
    H M SetEntries(DWORD, DWORD b, DWORD n, LPPALETTEENTRY p) { for (DWORD i = 0; i < n && b + i < 256; i++) e[b + i] = p[i]; return DD_OK; }
};

// ---- Direct3D ----
static void fillD3DDesc(D3DDEVICEDESC& d) {
    memset(&d, 0, sizeof d);
    d.dwSize = sizeof d;
    d.dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_LINECAPS | D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH | D3DDD_DEVICEZBUFFERBITDEPTH;
    d.dcmColorModel = D3DCOLOR_RGB;
    d.dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_DRAWPRIMITIVES2 |
                  D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_CANRENDERAFTERFLIP;
    D3DPRIMCAPS& p = d.dpcTriCaps;
    p.dwSize = sizeof p;
    p.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
    p.dwRasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_DITHER;
    p.dwZCmpCaps = p.dwAlphaCmpCaps = 0xFF;
    p.dwSrcBlendCaps = p.dwDestBlendCaps = 0x1FFF;
    p.dwShadeCaps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARFLATRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                    D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD;
    p.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TRANSPARENCY;
    p.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                            D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    p.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA | D3DPTBLENDCAPS_MODULATEALPHA |
                           D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
    p.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_INDEPENDENTUV;
    d.dpcLineCaps = p;
    d.dwDeviceRenderBitDepth = DDBD_16;
    d.dwDeviceZBufferBitDepth = DDBD_16;
    d.dwMinTextureWidth = d.dwMinTextureHeight = 1;
    d.dwMaxTextureWidth = d.dwMaxTextureHeight = 2048;
    d.dwMaxTextureRepeat = 2048; d.dwMaxTextureAspectRatio = 2048;
    d.dwMaxAnisotropy = 1;
    d.dvGuardBandLeft = d.dvGuardBandTop = -4096.f; d.dvGuardBandRight = d.dvGuardBandBottom = 4096.f;
    d.dwFVFCaps = 1;
    d.dwTextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 | D3DTEXOPCAPS_MODULATE |
                        D3DTEXOPCAPS_MODULATE2X | D3DTEXOPCAPS_MODULATE4X | D3DTEXOPCAPS_ADD | D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDDIFFUSEALPHA;
    d.wMaxTextureBlendStages = 1; d.wMaxSimultaneousTextures = 1;
}

static void clearRects(DWORD n, LPD3DRECT r, DWORD f, DWORD color, float z) {
    Surface* t = Surface::s_target;
    if (!t || !t->gpu()) return;
    uint16_t c = uint16_t((color >> 8 & 0xF800) | (color >> 5 & 0x7E0) | (color >> 3 & 0x1F));
    for (DWORD i = 0; i < (n ? n : 1); i++) {
        RECT q = n ? RECT{ r[i].x1, r[i].y1, r[i].x2, r[i].y2 } : RECT{ 0, 0, t->w, t->h };
        if (f & D3DCLEAR_TARGET) { rtClearColor(t->rt, &q, c); t->cpuValid = false; }
        if (f & D3DCLEAR_ZBUFFER) rtClearDepth(t->rt, &q, z);
    }
}

struct Viewport : Ref<IDirect3DViewport3> {
    D3DVIEWPORT2 v2 = {}; D3DVIEWPORT v1 = {};
    RECT area = {};
    void setArea(DWORD x, DWORD y, DWORD w, DWORD h) { area = { LONG(x), LONG(y), LONG(x + w), LONG(y + h) }; }
    H M Initialize(LPDIRECT3D) { return DD_OK; }
    H M GetViewport(LPD3DVIEWPORT p) { *p = v1; return DD_OK; }
    H M SetViewport(LPD3DVIEWPORT p) { v1 = *p; setArea(p->dwX, p->dwY, p->dwWidth, p->dwHeight); return DD_OK; }
    H M TransformVertices(DWORD, LPD3DTRANSFORMDATA, DWORD, LPDWORD) STUB("TransformVertices")
    H M LightElements(DWORD, LPD3DLIGHTDATA) STUB("LightElements")
    H M SetBackground(D3DMATERIALHANDLE) { return DD_OK; }
    H M GetBackground(LPD3DMATERIALHANDLE, LPBOOL) STUB("GetBackground")
    H M SetBackgroundDepth(LPDIRECTDRAWSURFACE) STUB("SetBackgroundDepth")
    H M GetBackgroundDepth(LPDIRECTDRAWSURFACE*, LPBOOL) STUB("GetBackgroundDepth")
    H M Clear(DWORD n, LPD3DRECT r, DWORD f) { clearRects(n, r, f, 0, 1.f); return DD_OK; }
    H M AddLight(LPDIRECT3DLIGHT) { return DD_OK; }
    H M DeleteLight(LPDIRECT3DLIGHT) { return DD_OK; }
    H M NextLight(LPDIRECT3DLIGHT, LPDIRECT3DLIGHT*, DWORD) STUB("NextLight")
    H M GetViewport2(LPD3DVIEWPORT2 p) { *p = v2; return DD_OK; }
    H M SetViewport2(LPD3DVIEWPORT2 p) { v2 = *p; setArea(p->dwX, p->dwY, p->dwWidth, p->dwHeight); return DD_OK; }
    H M SetBackgroundDepth2(LPDIRECTDRAWSURFACE4) STUB("SetBackgroundDepth2")
    H M GetBackgroundDepth2(LPDIRECTDRAWSURFACE4*, LPBOOL) STUB("GetBackgroundDepth2")
    H M Clear2(DWORD n, LPD3DRECT r, DWORD f, D3DCOLOR c, D3DVALUE z, DWORD) { clearRects(n, r, f, c, z); return DD_OK; }
};
struct Material : Ref<IDirect3DMaterial3> {
    D3DMATERIAL m = {};
    H M SetMaterial(LPD3DMATERIAL p) { m = *p; return DD_OK; }
    H M GetMaterial(LPD3DMATERIAL p) { *p = m; return DD_OK; }
    H M GetHandle(LPDIRECT3DDEVICE3, LPD3DMATERIALHANDLE h) { *h = 1; return DD_OK; }
};

struct Device : Ref<IDirect3DDevice3> {
    IDirect3D3* d3d;
    Surface* target;
    Texture* tex = nullptr;
    IDirect3DViewport3* vp = nullptr;
    GlState st;
    DWORD rs[256] = {}, tss[32] = {}, ls[16] = {};
    D3DMATRIX mat[8] = {};

    Device(IDirect3D3* o, Surface* t) : d3d(o), target(t) {
        t->AddRef();
        Surface::s_target = t;
        memset(&st, 0, sizeof st); // clear padding: states are compared with memcmp
        st = GlState();
    }
    ~Device() {
        if (glReady()) glFlushBatch();
        if (tex) tex->Release();
        if (vp) vp->Release();
        if (Surface::s_target == target) Surface::s_target = nullptr;
        target->Release();
    }
    H M GetCaps(LPD3DDEVICEDESC a, LPD3DDEVICEDESC b) { if (a) fillD3DDesc(*a); if (b) fillD3DDesc(*b); return DD_OK; }
    H M GetStats(LPD3DSTATS) STUB("GetStats")
    H M AddViewport(LPDIRECT3DVIEWPORT3) { return DD_OK; }
    H M DeleteViewport(LPDIRECT3DVIEWPORT3) { return DD_OK; }
    H M NextViewport(LPDIRECT3DVIEWPORT3, LPDIRECT3DVIEWPORT3*, DWORD) STUB("NextViewport")
    H M EnumTextureFormats(LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx) {
        PixFmt f[] = { PF_565, PF_1555, PF_4444 };
        for (PixFmt x : f) { DDPIXELFORMAT p; fillPF(p, x); if (cb(&p, ctx) != D3DENUMRET_OK) break; }
        return DD_OK;
    }
    H M BeginScene() { return DD_OK; }
    H M EndScene() { if (glReady()) glFlushBatch(); return DD_OK; }
    H M GetDirect3D(LPDIRECT3D3* o) { *o = d3d; d3d->AddRef(); return DD_OK; }
    H M SetCurrentViewport(LPDIRECT3DVIEWPORT3 v) { if (v) v->AddRef(); if (vp) vp->Release(); vp = v; return DD_OK; }
    H M GetCurrentViewport(LPDIRECT3DVIEWPORT3* v) { *v = vp; if (vp) vp->AddRef(); return DD_OK; }
    H M SetRenderTarget(LPDIRECTDRAWSURFACE4 s, DWORD) {
        s->AddRef(); target->Release();
        Surface::s_target = target = static_cast<Surface*>(s);
        return DD_OK;
    }
    H M GetRenderTarget(LPDIRECTDRAWSURFACE4* s) { *s = target; target->AddRef(); return DD_OK; }
    H M Begin(D3DPRIMITIVETYPE, DWORD, DWORD) STUB("Device::Begin")
    H M BeginIndexed(D3DPRIMITIVETYPE, DWORD, LPVOID, DWORD, DWORD) STUB("Device::BeginIndexed")
    H M Vertex(LPVOID) STUB("Device::Vertex")
    H M Index(WORD) STUB("Device::Index")
    H M End(DWORD) STUB("Device::End")
    H M GetRenderState(D3DRENDERSTATETYPE t, LPDWORD v) { *v = (DWORD)t < 256 ? rs[t] : 0; return DD_OK; }
    H M SetRenderState(D3DRENDERSTATETYPE t, DWORD v) {
        if ((DWORD)t < 256) rs[t] = v;
        switch ((DWORD)t) {
        case D3DRENDERSTATE_TEXTUREADDRESS: st.addressU = st.addressV = v; break;
        case D3DRENDERSTATE_ZENABLE: st.zEnable = v != 0; break;
        case D3DRENDERSTATE_FILLMODE: st.fill = v; break;
        case D3DRENDERSTATE_SHADEMODE: st.flat = v == D3DSHADE_FLAT; break;
        case D3DRENDERSTATE_ZWRITEENABLE: st.zWrite = v != 0; break;
        case D3DRENDERSTATE_ALPHATESTENABLE: st.alphaTest = v != 0; break;
        case D3DRENDERSTATE_TEXTUREMAG: st.linear = v != D3DFILTER_NEAREST; break;
        case D3DRENDERSTATE_TEXTUREMIN: break; // follows the magnification filter
        case D3DRENDERSTATE_SRCBLEND: st.src = v; break;
        case D3DRENDERSTATE_DESTBLEND: st.dst = v; break;
        case D3DRENDERSTATE_CULLMODE: st.cull = v; break;
        case D3DRENDERSTATE_ZFUNC: st.zFunc = v; break;
        case D3DRENDERSTATE_ALPHAREF: st.alphaRef = v & 255; break;
        case D3DRENDERSTATE_ALPHAFUNC: st.alphaFunc = v; break;
        case D3DRENDERSTATE_ALPHABLENDENABLE: st.blend = v != 0; break;
        case D3DRENDERSTATE_FOGENABLE: st.fog = v != 0; break;
        case D3DRENDERSTATE_SPECULARENABLE: st.specular = v != 0; break;
        case D3DRENDERSTATE_FOGCOLOR: st.fogColor = v & 0xFFFFFF; break;
        case D3DRENDERSTATE_TEXTUREPERSPECTIVE: case D3DRENDERSTATE_DITHERENABLE: break;
        default: LOG_ONCE("render state %d = %lu not handled", t, v);
        }
        return DD_OK;
    }
    H M GetLightState(D3DLIGHTSTATETYPE t, LPDWORD v) { *v = (DWORD)t < 16 ? ls[t] : 0; return DD_OK; }
    H M SetLightState(D3DLIGHTSTATETYPE t, DWORD v) { if ((DWORD)t < 16) ls[t] = v; return DD_OK; } // fog arrives per vertex in specular alpha
    H M SetTransform(D3DTRANSFORMSTATETYPE t, LPD3DMATRIX m) { if ((DWORD)t < 8) mat[t] = *m; return DD_OK; }
    H M GetTransform(D3DTRANSFORMSTATETYPE t, LPD3DMATRIX m) { if ((DWORD)t < 8) *m = mat[t]; return DD_OK; }
    H M MultiplyTransform(D3DTRANSFORMSTATETYPE, LPD3DMATRIX) STUB("MultiplyTransform")
    // The game draws multi-pass surfaces with several UV sets per vertex and picks one with
    // D3DTSS_TEXCOORDINDEX. Repack any pre-transformed format into TLVert with the chosen set.
    int uvSet = 0;
    std::vector<TLVert> conv;
    bool convert(DWORD fvf, const void* v, DWORD n, const WORD* idx) {
        if ((fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW) { LOG_ONCE("vertex format %lX not handled", fvf); return false; }
        DWORD sets = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
        DWORD dif = 16, spec = dif + ((fvf & D3DFVF_DIFFUSE) ? 4 : 0), uv = spec + ((fvf & D3DFVF_SPECULAR) ? 4 : 0);
        DWORD stride = uv + sets * 8;
        DWORD set = (DWORD)uvSet < sets ? uvSet : 0;
        conv.resize(n);
        for (DWORD i = 0; i < n; i++) {
            const BYTE* s = (const BYTE*)v + (idx ? idx[i] : i) * stride;
            TLVert& t = conv[i];
            memcpy(&t.x, s, 16);
            t.diffuse = (fvf & D3DFVF_DIFFUSE) ? *(const DWORD*)(s + dif) : 0xFFFFFFFF;
            t.specular = (fvf & D3DFVF_SPECULAR) ? *(const DWORD*)(s + spec) : 0xFF000000;
            if (sets) memcpy(&t.u, s + uv + set * 8, 8); else t.u = t.v = 0;
        }
        return true;
    }
    // Direct3D cuts everything at the edges of the viewport. Pirate's Moon relies on that for its zoom: it
    // draws whole strips of the enlarged scene that reach far outside the zoom's circle.
    RECT clipArea() const {
        if (!vp) return {};
        const RECT& a = static_cast<Viewport*>(vp)->area;
        // The game counts its last row and column differently here and there: near the edge means at the edge.
        bool all = a.left <= 1 && a.top <= 1 && a.right >= target->w - 1 && a.bottom >= target->h - 1;
        return all ? RECT{} : a;
    }
    H M DrawPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, LPVOID v, DWORD n, DWORD) {
        if (!target->gpu()) return DD_OK;
        if (fvf != D3DFVF_TLVERTEX || uvSet) {
            if (!convert(fvf, v, n, nullptr)) return DDERR_UNSUPPORTED;
            v = conv.data();
        }
        st.texture = tex ? tex->s->glTexture() : 0;
        st.clip = clipArea();
        glDraw(target->rt, st, type, (const TLVert*)v, n);
        target->cpuValid = false;
        return DD_OK;
    }
    H M DrawIndexedPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, LPVOID v, DWORD, LPWORD idx, DWORD n, DWORD f) {
        if (!convert(fvf, v, n, idx)) return DDERR_UNSUPPORTED;
        std::vector<TLVert> t(conv);
        int set = uvSet;
        uvSet = 0; // already chosen by convert()
        HRESULT hr = DrawPrimitive(type, D3DFVF_TLVERTEX, t.data(), n, f);
        uvSet = set;
        return hr;
    }
    H M DrawPrimitiveStrided(D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, DWORD) STUB("DrawPrimitiveStrided")
    H M DrawIndexedPrimitiveStrided(D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, LPWORD, DWORD, DWORD) STUB("DrawIndexedPrimitiveStrided")
    H M DrawPrimitiveVB(D3DPRIMITIVETYPE, LPDIRECT3DVERTEXBUFFER, DWORD, DWORD, DWORD) STUB("DrawPrimitiveVB")
    H M DrawIndexedPrimitiveVB(D3DPRIMITIVETYPE, LPDIRECT3DVERTEXBUFFER, LPWORD, DWORD, DWORD) STUB("DrawIndexedPrimitiveVB")
    H M ComputeSphereVisibility(LPD3DVECTOR, LPD3DVALUE, DWORD, DWORD, LPDWORD) STUB("ComputeSphereVisibility")
    H M GetTexture(DWORD, LPDIRECT3DTEXTURE2* o) { *o = tex; if (tex) tex->AddRef(); return DD_OK; }
    H M SetTexture(DWORD stage, LPDIRECT3DTEXTURE2 p) {
        if (stage) { LOG_ONCE("texture stage %lu ignored", stage); return DD_OK; }
        if (p) p->AddRef();
        if (tex) tex->Release();
        tex = static_cast<Texture*>(p);
        return DD_OK;
    }
    H M GetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE t, LPDWORD v) { *v = (DWORD)t < 32 ? tss[t] : 0; return DD_OK; }
    H M SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE t, DWORD v) {
        if (stage) { if (t == D3DTSS_COLOROP && v != D3DTOP_DISABLE) LOG_ONCE("second texture stage requested"); return DD_OK; }
        if ((DWORD)t < 32) tss[t] = v;
        switch ((DWORD)t) {
        case D3DTSS_COLOROP: st.colorOp = v; break;
        case D3DTSS_COLORARG1: st.colorArg1 = v; break;
        case D3DTSS_COLORARG2: st.colorArg2 = v; break;
        case D3DTSS_ALPHAOP: st.alphaOp = v; break;
        case D3DTSS_ALPHAARG1: st.alphaArg1 = v; break;
        case D3DTSS_ALPHAARG2: st.alphaArg2 = v; break;
        case D3DTSS_TEXCOORDINDEX: uvSet = v & 0xFFFF; break;
        case D3DTSS_ADDRESS: st.addressU = st.addressV = v; break;
        case D3DTSS_ADDRESSU: st.addressU = v; break;
        case D3DTSS_ADDRESSV: st.addressV = v; break;
        case D3DTSS_MAGFILTER: st.linear = v != D3DTFG_POINT; break;
        case D3DTSS_MINFILTER: case D3DTSS_MIPFILTER: break;
        default: LOG_ONCE("texture stage state %d = %lu not handled", t, v);
        }
        return DD_OK;
    }
    H M ValidateDevice(LPDWORD p) { if (p) *p = 1; return DD_OK; }
    H M SetClipStatus(LPD3DCLIPSTATUS) { return DD_OK; }
    H M GetClipStatus(LPD3DCLIPSTATUS) STUB("GetClipStatus")
};

struct DDraw;
struct D3D : IDirect3D3 {
    DDraw* dd;
    H M QueryInterface(REFIID i, void** o);
    ULONG M AddRef(); ULONG M Release();
    H M EnumDevices(LPD3DENUMDEVICESCALLBACK cb, LPVOID ctx) {
        static GUID hal = IID_IDirect3DHALDevice;
        D3DDEVICEDESC a, b;
        fillD3DDesc(a);
        memset(&b, 0, sizeof b); b.dwSize = sizeof b;
        char desc[] = "OpenGL hardware renderer", name[] = "Direct3D HAL";
        cb(&hal, desc, name, &a, &b, ctx);
        return DD_OK;
    }
    H M CreateLight(LPDIRECT3DLIGHT*, LPUNKNOWN) STUB("CreateLight")
    H M CreateMaterial(LPDIRECT3DMATERIAL3* o, LPUNKNOWN) { *o = new Material; return DD_OK; }
    H M CreateViewport(LPDIRECT3DVIEWPORT3* o, LPUNKNOWN) { *o = new Viewport; return DD_OK; }
    H M FindDevice(LPD3DFINDDEVICESEARCH, LPD3DFINDDEVICERESULT) STUB("FindDevice")
    H M CreateDevice(REFCLSID, LPDIRECTDRAWSURFACE4 s, LPDIRECT3DDEVICE3* o, LPUNKNOWN) {
        *o = new Device(this, static_cast<Surface*>(s));
        wlog("Direct3D device created");
        return DD_OK;
    }
    H M CreateVertexBuffer(LPD3DVERTEXBUFFERDESC, LPDIRECT3DVERTEXBUFFER*, DWORD, LPUNKNOWN) STUB("CreateVertexBuffer")
    H M EnumZBufferFormats(REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK cb, LPVOID ctx) {
        DDPIXELFORMAT p; fillPF(p, PF_Z);
        cb(&p, ctx);
        return DD_OK;
    }
    H M EvictManagedTextures() { return DD_OK; }
};

// ---- DirectDraw ----
static const SIZE kModes[] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 1024 }, { 1600, 1200 } };
static const DWORD kVidMem = 64 << 20; // plenty for 1999, small enough for the game's signed maths

struct DDraw1 : IDirectDraw { DDraw* dd;
    H M QueryInterface(REFIID, void**); ULONG M AddRef(); ULONG M Release();
    H M Compact(); H M CreateClipper(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*); H M CreatePalette(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE*, IUnknown*);
    H M CreateSurface(LPDDSURFACEDESC, LPDIRECTDRAWSURFACE*, IUnknown*); H M DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*);
    H M EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK); H M EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK);
    H M FlipToGDISurface(); H M GetCaps(LPDDCAPS, LPDDCAPS); H M GetDisplayMode(LPDDSURFACEDESC); H M GetFourCCCodes(LPDWORD, LPDWORD);
    H M GetGDISurface(LPDIRECTDRAWSURFACE*); H M GetMonitorFrequency(LPDWORD); H M GetScanLine(LPDWORD); H M GetVerticalBlankStatus(LPBOOL);
    H M Initialize(GUID*); H M RestoreDisplayMode(); H M SetCooperativeLevel(HWND, DWORD); H M SetDisplayMode(DWORD, DWORD, DWORD);
    H M WaitForVerticalBlank(DWORD, HANDLE);
};

struct DDraw : IDirectDraw4 {
    LONG ref = 1;
    DDraw1 v1; D3D d3d;
    DDraw() { v1.dd = this; d3d.dd = this; }
    H M QueryInterface(REFIID i, void** o) {
        if (!o) return E_POINTER;
        *o = nullptr;
        if (i == IID_IDirectDraw) *o = &v1;
        else if (i == IID_IUnknown || i == IID_IDirectDraw2 || i == IID_IDirectDraw4) *o = static_cast<IDirectDraw4*>(this);
        else if (i == IID_IDirect3D3) *o = &d3d;
        else { wlog("DirectDraw::QueryInterface %08lX unsupported", i.Data1); return E_NOINTERFACE; }
        AddRef();
        return DD_OK;
    }
    ULONG M AddRef() { return InterlockedIncrement(&ref); }
    ULONG M Release() { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return r; }
    H M Compact() { return DD_OK; }
    H M CreateClipper(DWORD, LPDIRECTDRAWCLIPPER* o, IUnknown*) { *o = new Clipper; return DD_OK; }
    H M CreatePalette(DWORD, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE* o, IUnknown*) {
        auto p = new Palette;
        if (e) memcpy(p->e, e, sizeof p->e);
        *o = p;
        return DD_OK;
    }
    H M CreateSurface(LPDDSURFACEDESC2 d, LPDIRECTDRAWSURFACE4* o, IUnknown*) {
        if (!d || !o) return DDERR_INVALIDPARAMS;
        bool two = d->dwSize >= sizeof(DDSURFACEDESC2);
        DDSCAPS2 c = {};
        c.dwCaps = d->ddsCaps.dwCaps;
        if (two) c = d->ddsCaps;
        bool prim = (c.dwCaps & DDSCAPS_PRIMARYSURFACE) != 0;
        int w = prim || !(d->dwFlags & DDSD_WIDTH) ? g_win.logicalW : d->dwWidth;
        int h = prim || !(d->dwFlags & DDSD_HEIGHT) ? g_win.logicalH : d->dwHeight;
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return DDERR_INVALIDPARAMS;
        PixFmt f = (c.dwCaps & DDSCAPS_ZBUFFER) ? PF_Z : (d->dwFlags & DDSD_PIXELFORMAT) ? parsePF(d->ddpfPixelFormat) : PF_565;
        if (prim && g_win.hwnd && !glInit(g_win.hwnd)) return DDERR_GENERIC;
        Surface* s = new Surface(w, h, f, c);
        if (prim) {
            g_primary = s;
            if ((d->dwFlags & DDSD_BACKBUFFERCOUNT) && d->dwBackBufferCount) {
                DDSCAPS2 bc = {};
                bc.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_VIDEOMEMORY | (c.dwCaps & DDSCAPS_3DDEVICE);
                s->back = new Surface(w, h, f, bc);
            }
        }
        if (!(c.dwCaps & DDSCAPS_TEXTURE)) wlog("surface %dx%d caps %lX%s", w, h, c.dwCaps, s->back ? " +back buffer" : "");
        *o = s;
        return DD_OK;
    }
    H M DuplicateSurface(LPDIRECTDRAWSURFACE4, LPDIRECTDRAWSURFACE4*) STUB("DuplicateSurface")
    H M EnumDisplayModes(DWORD, LPDDSURFACEDESC2, LPVOID ctx, LPDDENUMMODESCALLBACK2 cb) {
        for (auto& m : kModes) { DDSURFACEDESC2 d; modeDesc(d, sizeof d, m.cx, m.cy); if (cb(&d, ctx) != DDENUMRET_OK) break; }
        return DD_OK;
    }
    static void modeDesc(DDSURFACEDESC2& d, DWORD size, int w, int h) {
        memset(&d, 0, size);
        d.dwSize = size;
        d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        d.dwWidth = w; d.dwHeight = h; d.lPitch = w * 2; d.dwRefreshRate = 60;
        fillPF(d.ddpfPixelFormat, PF_565);
    }
    H M EnumSurfaces(DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK2) STUB("EnumSurfaces")
    H M FlipToGDISurface() { return DD_OK; }
    static void caps(LPDDCAPS c) {
        if (!c) return;
        DWORD size = c->dwSize;
        if (size < 64 || size > sizeof(DDCAPS)) size = sizeof(DDCAPS_DX6);
        DDCAPS t = {};
        t.dwSize = size;
        t.dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY | DDCAPS_CANCLIP | DDCAPS_CANBLTSYSMEM;
        t.dwCaps2 = DDCAPS2_CANRENDERWINDOWED | DDCAPS2_WIDESURFACES; // no NONLOCALVIDMEM: the AGP path is not needed
        t.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
        t.dwVidMemTotal = t.dwVidMemFree = kVidMem;
        t.dwZBufferBitDepths = DDBD_16;
        t.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER | DDSCAPS_OFFSCREENPLAIN |
                           DDSCAPS_PRIMARYSURFACE | DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
        memcpy(c, &t, size);
    }
    H M GetCaps(LPDDCAPS a, LPDDCAPS b) { caps(a); caps(b); return DD_OK; }
    H M GetDisplayMode(LPDDSURFACEDESC2 d) {
        modeDesc(*d, d->dwSize == sizeof(DDSURFACEDESC) ? sizeof(DDSURFACEDESC) : sizeof(DDSURFACEDESC2), g_win.logicalW, g_win.logicalH);
        return DD_OK;
    }
    H M GetFourCCCodes(LPDWORD n, LPDWORD) { if (n) *n = 0; return DD_OK; }
    H M GetGDISurface(LPDIRECTDRAWSURFACE4* o) { *o = g_primary; if (!g_primary) return DDERR_NOTFOUND; g_primary->AddRef(); return DD_OK; }
    H M GetMonitorFrequency(LPDWORD f) { *f = 60; return DD_OK; }
    H M GetScanLine(LPDWORD l) { *l = 0; return DD_OK; }
    H M GetVerticalBlankStatus(LPBOOL b) { *b = TRUE; return DD_OK; }
    H M Initialize(GUID*) { return DDERR_ALREADYINITIALIZED; }
    H M RestoreDisplayMode() { return DD_OK; }
    H M SetCooperativeLevel(HWND h, DWORD f) {
        wlog("SetCooperativeLevel %p flags %lX", h, f);
        if (h) attachWindow(h);
        return DD_OK;
    }
    H M SetDisplayMode(DWORD w, DWORD h, DWORD bpp, DWORD, DWORD) {
        wlog("SetDisplayMode %lux%lux%lu", w, h, bpp);
        if (bpp != 16) return DDERR_INVALIDMODE;
        setLogicalMode(w, h);
        return DD_OK;
    }
    H M WaitForVerticalBlank(DWORD, HANDLE) { presentIfPending(); return DD_OK; }
    H M GetAvailableVidMem(LPDDSCAPS2, LPDWORD t, LPDWORD f) { if (t) *t = kVidMem; if (f) *f = kVidMem; return DD_OK; }
    H M GetSurfaceFromDC(HDC, LPDIRECTDRAWSURFACE4*) STUB("GetSurfaceFromDC")
    H M RestoreAllSurfaces() { return DD_OK; }
    H M TestCooperativeLevel() { return DD_OK; }
    H M GetDeviceIdentifier(LPDDDEVICEIDENTIFIER p, DWORD) {
        memset(p, 0, sizeof *p);
        strcpy_s(p->szDriver, "ddraw.dll"); strcpy_s(p->szDescription, "MW3 OpenGL wrapper");
        return DD_OK;
    }
};

H M D3D::QueryInterface(REFIID i, void** o) { return dd->QueryInterface(i, o); }
ULONG M D3D::AddRef() { return dd->AddRef(); }
ULONG M D3D::Release() { return dd->Release(); }

// Version 1 differs from 2 only in SetDisplayMode's argument count.
H M DDraw1::QueryInterface(REFIID i, void** o) { return dd->QueryInterface(i, o); }
ULONG M DDraw1::AddRef() { return dd->AddRef(); }
ULONG M DDraw1::Release() { return dd->Release(); }
H M DDraw1::Compact() { return DD_OK; }
H M DDraw1::CreateClipper(DWORD f, LPDIRECTDRAWCLIPPER* o, IUnknown* u) { return dd->CreateClipper(f, o, u); }
H M DDraw1::CreatePalette(DWORD f, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE* o, IUnknown* u) { return dd->CreatePalette(f, e, o, u); }
H M DDraw1::CreateSurface(LPDDSURFACEDESC d, LPDIRECTDRAWSURFACE* o, IUnknown* u) { return dd->CreateSurface((LPDDSURFACEDESC2)d, (LPDIRECTDRAWSURFACE4*)o, u); }
H M DDraw1::DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) STUB("DuplicateSurface")
H M DDraw1::EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID ctx, LPDDENUMMODESCALLBACK cb) {
    for (auto& m : kModes) { DDSURFACEDESC2 d; DDraw::modeDesc(d, sizeof(DDSURFACEDESC), m.cx, m.cy); if (cb((LPDDSURFACEDESC)&d, ctx) != DDENUMRET_OK) break; }
    return DD_OK;
}
H M DDraw1::EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) STUB("EnumSurfaces")
H M DDraw1::FlipToGDISurface() { return DD_OK; }
H M DDraw1::GetCaps(LPDDCAPS a, LPDDCAPS b) { return dd->GetCaps(a, b); }
H M DDraw1::GetDisplayMode(LPDDSURFACEDESC d) { return dd->GetDisplayMode((LPDDSURFACEDESC2)d); }
H M DDraw1::GetFourCCCodes(LPDWORD a, LPDWORD b) { return dd->GetFourCCCodes(a, b); }
H M DDraw1::GetGDISurface(LPDIRECTDRAWSURFACE* o) { return dd->GetGDISurface((LPDIRECTDRAWSURFACE4*)o); }
H M DDraw1::GetMonitorFrequency(LPDWORD f) { return dd->GetMonitorFrequency(f); }
H M DDraw1::GetScanLine(LPDWORD l) { return dd->GetScanLine(l); }
H M DDraw1::GetVerticalBlankStatus(LPBOOL b) { return dd->GetVerticalBlankStatus(b); }
H M DDraw1::Initialize(GUID*) { return DDERR_ALREADYINITIALIZED; }
H M DDraw1::RestoreDisplayMode() { return DD_OK; }
H M DDraw1::SetCooperativeLevel(HWND h, DWORD f) { return dd->SetCooperativeLevel(h, f); }
H M DDraw1::SetDisplayMode(DWORD w, DWORD h, DWORD b) { return dd->SetDisplayMode(w, h, b, 0, 0); }
H M DDraw1::WaitForVerticalBlank(DWORD f, HANDLE e) { return dd->WaitForVerticalBlank(f, e); }

// ---- exports ----
extern "C" HRESULT WINAPI X_DirectDrawCreate(GUID*, LPDIRECTDRAW* o, IUnknown*) {
    if (!o) return DDERR_INVALIDPARAMS;
    *o = &(new DDraw)->v1;
    return DD_OK;
}
// Pirate's Moon refuses to start without DirectX 7, but only creates this object and releases it again.
// It draws with the same older interfaces as MechWarrior 3, so there is no real DirectX 7 support here.
extern "C" HRESULT WINAPI X_DirectDrawCreateEx(GUID*, LPVOID* o, REFIID, IUnknown*) {
    if (!o) return DDERR_INVALIDPARAMS;
    wlog("DirectX 7 check answered");
    *o = static_cast<IDirectDraw4*>(new DDraw);
    return DD_OK;
}
extern "C" HRESULT WINAPI X_DirectDrawCreateClipper(DWORD, LPDIRECTDRAWCLIPPER* o, IUnknown*) { *o = new Clipper; return DD_OK; }
extern "C" HRESULT WINAPI X_DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, LPVOID ctx) {
    char d[] = "Primary Display Driver", n[] = "display";
    cb(nullptr, d, n, ctx);
    return DD_OK;
}
extern "C" HRESULT WINAPI X_DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA cb, LPVOID ctx, DWORD) {
    char d[] = "Primary Display Driver", n[] = "display";
    cb(nullptr, d, n, ctx, nullptr);
    return DD_OK;
}
