// OpenGL backend. Targets are stored top row first, so only the final present flips.
#include "common.h"
#include <algorithm>
#include <GL/gl.h>
#include <stdio.h>
#include <stddef.h>
#include <unordered_map>

#define GL_FN(X) \
    X(void,   glGenFramebuffers, (GLsizei, GLuint*)) \
    X(void,   glDeleteFramebuffers, (GLsizei, const GLuint*)) \
    X(void,   glBindFramebuffer, (GLenum, GLuint)) \
    X(void,   glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum)) \
    X(void,   glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(void,   glGenBuffers, (GLsizei, GLuint*)) \
    X(void,   glBindBuffer, (GLenum, GLuint)) \
    X(void,   glBufferData, (GLenum, ptrdiff_t, const void*, GLenum)) \
    X(void,   glGenVertexArrays, (GLsizei, GLuint*)) \
    X(void,   glBindVertexArray, (GLuint)) \
    X(void,   glEnableVertexAttribArray, (GLuint)) \
    X(void,   glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
    X(GLuint, glCreateShader, (GLenum)) \
    X(void,   glShaderSource, (GLuint, GLsizei, const char* const*, const GLint*)) \
    X(void,   glCompileShader, (GLuint)) \
    X(void,   glGetShaderiv, (GLuint, GLenum, GLint*)) \
    X(void,   glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, char*)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void,   glAttachShader, (GLuint, GLuint)) \
    X(void,   glLinkProgram, (GLuint)) \
    X(void,   glGetProgramiv, (GLuint, GLenum, GLint*)) \
    X(void,   glUseProgram, (GLuint)) \
    X(GLint,  glGetUniformLocation, (GLuint, const char*)) \
    X(void,   glUniform1i, (GLint, GLint)) \
    X(void,   glUniform1f, (GLint, GLfloat)) \
    X(void,   glUniform2f, (GLint, GLfloat, GLfloat)) \
    X(void,   glUniform3f, (GLint, GLfloat, GLfloat, GLfloat)) \
    X(void,   glUniform3i, (GLint, GLint, GLint, GLint)) \
    X(void,   glGenerateMipmap, (GLenum))
#define DECL(r, n, a) typedef r (APIENTRY* PFN_##n) a; static PFN_##n n;
GL_FN(DECL)
static void (APIENTRY* pClipControl)(GLenum, GLenum);
static BOOL (APIENTRY* pSwapInterval)(int);

enum {
    FB = 0x8D40, READ_FB = 0x8CA8, DRAW_FB = 0x8CA9, COLOR0 = 0x8CE0, DEPTH_ATT = 0x8D00, FB_OK = 0x8CD5,
    ARRAY_BUF = 0x8892, STREAM_DRAW_ = 0x88E0, VS = 0x8B31, FS = 0x8B30, COMPILE_OK = 0x8B81, LINK_OK = 0x8B82,
    DEPTH32F = 0x8CAC, DEPTH_CLAMP_ = 0x864F, CLAMP_EDGE = 0x812F, BGRA_ = 0x80E1, MAX_LEVEL = 0x813D,
    MAX_ANISO = 0x84FE, US565 = 0x8363, US1555R = 0x8366, US4444R = 0x8365, UPPER_LEFT_ = 0x8CA2,
    LOWER_LEFT_ = 0x8CA1, ZERO_ONE = 0x935F
};

static HGLRC s_rc;
static HDC s_dc;
static HWND s_hwnd;
static DWORD s_thread;
static bool s_zeroOne;
static GLuint s_vao, s_vbo, s_prog, s_quadProg, s_shrinkProg, s_emptyVao, s_scratchTex, s_downFbo, s_downTex;
static int s_downW, s_downH;
static struct { GLint size, zoom, tex, hasTex, cop, aop, fog, fogColor, spec, atest, aref; } U;
static struct { GLint tex, dst, uv, flip; } Q, QS; // QS: shrinking

bool glReady() { return s_rc != nullptr; }
bool glSameThread() { return GetCurrentThreadId() == s_thread; }

static GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, COMPILE_OK, &ok);
    if (!ok) { char b[2048] = ""; glGetShaderInfoLog(s, sizeof b, nullptr, b); wlog("shader error: %s", b); }
    return s;
}
static GLuint link(const char* vs, const char* fs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(VS, vs));
    glAttachShader(p, compile(FS, fs));
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, LINK_OK, &ok);
    if (!ok) wlog("program link failed");
    return p;
}

// Pre-transformed vertices: rebuild clip space from screen position and 1/w so that GL does
// perspective-correct interpolation. +0.5: D3D6 puts pixel centres on integers, GL on halves.
static const char* kVS = R"(#version 330 compatibility
layout(location=0) in vec4 aPos;
layout(location=1) in vec4 aDiffuse;
layout(location=2) in vec4 aSpecular;
layout(location=3) in vec2 aUV;
uniform vec2 uSize; uniform float uZeroOne;
out vec4 vD; out vec4 vS; out vec2 vT;
void main() {
    float w = aPos.w > 0.0 ? 1.0 / aPos.w : 1.0;
    vec2 p = (aPos.xy + 0.5) / uSize * 2.0 - 1.0;
    float z = uZeroOne > 0.5 ? aPos.z : aPos.z * 2.0 - 1.0;
    gl_Position = vec4(p * w, z * w, w);
    vD = aDiffuse; vS = aSpecular; vT = aUV;
})";
static const char* kFS = R"(#version 330 compatibility
in vec4 vD; in vec4 vS; in vec2 vT;
uniform sampler2D uTex; uniform int uHasTex; uniform ivec3 uCop; uniform ivec3 uAop;
uniform int uFog; uniform vec3 uFogColor; uniform int uSpec; uniform int uATest; uniform float uARef;
out vec4 oC;
vec4 arg(int a, vec4 t) {
    int k = a & 15;
    vec4 v = k == 2 ? t : (k == 4 ? vS : vD);
    if ((a & 16) != 0) v = 1.0 - v;
    if ((a & 32) != 0) v = v.aaaa;
    return v;
}
vec4 op(int o, vec4 a, vec4 b, float ta) {
    if (o == 1) return vD;
    if (o == 2) return a;
    if (o == 3) return b;
    if (o == 5) return a * b * 2.0;
    if (o == 6) return a * b * 4.0;
    if (o == 7) return a + b;
    if (o == 8) return a + b - 0.5;
    if (o == 9) return (a + b - 0.5) * 2.0;
    if (o == 10) return a - b;
    if (o == 11) return a + b - a * b;
    if (o == 12) return mix(b, a, vD.a);
    if (o == 13) return mix(b, a, ta);
    return a * b;
}
bool cmp(int f, float a, float r) {
    if (f == 1) return false; if (f == 2) return a < r; if (f == 3) return abs(a - r) < 0.002;
    if (f == 4) return a <= r; if (f == 5) return a > r; if (f == 6) return abs(a - r) >= 0.002;
    if (f == 7) return a >= r; return true;
}
void main() {
    vec4 c = vD;
    if (uHasTex != 0) {
        vec4 t = texture(uTex, vT);
        c.rgb = clamp(op(uCop.x, arg(uCop.y, t), arg(uCop.z, t), t.a).rgb, 0.0, 1.0);
        c.a = clamp(op(uAop.x, arg(uAop.y, t), arg(uAop.z, t), t.a).a, 0.0, 1.0);
    }
    if (uATest != 0 && !cmp(uATest, c.a, uARef)) discard;
    if (uSpec != 0) c.rgb = min(c.rgb + vS.rgb, 1.0);
    if (uFog != 0) c.rgb = mix(uFogColor, c.rgb, vS.a);
    oC = c;
    // The models have surfaces lying almost on each other. Coarse depth makes those tie, so the later one
    // wins as the game expects; exact depth shows black patches and flicker instead. Close up: the 16 bits
    // the game asked for. From about 27 m, where those get too coarse: steps of 1 in 1/z, about 0.1 m.
    float z = gl_FragCoord.z;
    gl_FragDepth = z >= 1.0 / 256.0 ? floor(z * 65535.0 + 0.5) / 65535.0 : z > 0.0 ? 1.0 / floor(1.0 / z + 0.5) : 0.0;
})";
static const char* kQuadVS = R"(#version 330 compatibility
uniform vec4 uDst; uniform vec4 uUV; out vec2 vT;
void main() {
    vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    gl_Position = vec4(mix(uDst.xy, uDst.zw, c), 0.0, 1.0);
    vT = mix(uUV.xy, uUV.zw, c);
})";
static const char* kQuadFS = R"(#version 330 compatibility
in vec2 vT; uniform sampler2D uTex; out vec4 oC;
void main() { vec4 t = texture(uTex, vT); if (t.a < 0.5) discard; oC = vec4(t.rgb, 1.0); })";

// For the finished picture when it is larger than the window: the average of everything a pixel covers.
static const char* kShrinkFS = R"(#version 330 compatibility
in vec2 vT; uniform sampler2D uTex; out vec4 oC;
void main() {
    ivec2 size = textureSize(uTex, 0);
    vec2 r = vec2(abs(dFdx(vT.x)), abs(dFdy(vT.y))) * vec2(size), a = vT * vec2(size) - r * 0.5, b = a + r;
    vec3 sum = vec3(0.0); float all = 0.0;
    for (int y = int(floor(a.y)); float(y) < b.y; y++) for (int x = int(floor(a.x)); float(x) < b.x; x++) {
        vec2 p = vec2(x, y), k = max(min(b, p + 1.0) - max(a, p), 0.0);
        sum += texelFetch(uTex, clamp(ivec2(x, y), ivec2(0), size - 1), 0).rgb * (k.x * k.y); all += k.x * k.y;
    }
    oC = vec4(sum / all, 1.0);
})";

static void (APIENTRY* pUniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);

bool glInit(HWND h) {
    if (s_rc && s_hwnd == h) return true;
    HDC dc = GetDC(h);
    PIXELFORMATDESCRIPTOR pfd = { sizeof pfd, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    int pf = ChoosePixelFormat(dc, &pfd);
    if (!pf || (GetPixelFormat(dc) == 0 && !SetPixelFormat(dc, pf, &pfd))) {
        wlog("SetPixelFormat failed: %lu", GetLastError());
        return false;
    }
    if (s_rc) { // the game made a new window: keep the context, move it over
        glFlushBatch();
        if (!wglMakeCurrent(dc, s_rc)) { wlog("moving GL context failed: %lu", GetLastError()); return false; }
        s_dc = dc; s_hwnd = h;
        if (pSwapInterval) pSwapInterval(cfg.vsync);
        return true;
    }
    HGLRC rc = wglCreateContext(dc);
    if (!rc || !wglMakeCurrent(dc, rc)) { wlog("GL context creation failed: %lu", GetLastError()); return false; }
    wlog("OpenGL %s | %s", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    bool ok = true;
#define LOAD(r, n, a) n = (PFN_##n)wglGetProcAddress(#n); if (!n) { wlog("missing GL function " #n); ok = false; }
    GL_FN(LOAD)
    pUniform4f = (decltype(pUniform4f))wglGetProcAddress("glUniform4f");
    if (!ok || !pUniform4f) {
        wlog("OpenGL 3.3 is required");
        MessageBoxA(h, "The MechWarrior 3 wrapper needs a graphics driver with OpenGL 3.3 or newer.", "MW3 wrapper", MB_ICONERROR);
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(rc);
        return false;
    }
    pClipControl = (decltype(pClipControl))wglGetProcAddress("glClipControl");
    pSwapInterval = (decltype(pSwapInterval))wglGetProcAddress("wglSwapIntervalEXT");
    if (pSwapInterval) pSwapInterval(cfg.vsync);
    s_rc = rc; s_dc = dc; s_hwnd = h; s_thread = GetCurrentThreadId();
    s_zeroOne = pClipControl != nullptr;
    if (s_zeroOne) pClipControl(LOWER_LEFT_, ZERO_ONE);

    s_prog = link(kVS, kFS);
    s_quadProg = link(kQuadVS, kQuadFS);
    glUseProgram(s_prog);
    U = { glGetUniformLocation(s_prog, "uSize"), glGetUniformLocation(s_prog, "uZeroOne"), glGetUniformLocation(s_prog, "uTex"),
          glGetUniformLocation(s_prog, "uHasTex"), glGetUniformLocation(s_prog, "uCop"), glGetUniformLocation(s_prog, "uAop"),
          glGetUniformLocation(s_prog, "uFog"), glGetUniformLocation(s_prog, "uFogColor"), glGetUniformLocation(s_prog, "uSpec"),
          glGetUniformLocation(s_prog, "uATest"), glGetUniformLocation(s_prog, "uARef") };
    glUniform1f(U.zoom, s_zeroOne ? 1.f : 0.f);
    glUniform1i(U.tex, 0);
    glUseProgram(s_quadProg);
    Q = { glGetUniformLocation(s_quadProg, "uTex"), glGetUniformLocation(s_quadProg, "uDst"), glGetUniformLocation(s_quadProg, "uUV"), -1 };
    glUniform1i(Q.tex, 0);
    s_shrinkProg = link(kQuadVS, kShrinkFS);
    glUseProgram(s_shrinkProg);
    QS = { glGetUniformLocation(s_shrinkProg, "uTex"), glGetUniformLocation(s_shrinkProg, "uDst"), glGetUniformLocation(s_shrinkProg, "uUV"), -1 };
    glUniform1i(QS.tex, 0);

    glGenVertexArrays(1, &s_emptyVao);
    glGenVertexArrays(1, &s_vao);
    glGenBuffers(1, &s_vbo);
    glBindVertexArray(s_vao);
    glBindBuffer(ARRAY_BUF, s_vbo);
    for (int i = 0; i < 4; i++) glEnableVertexAttribArray(i);
    glVertexAttribPointer(0, 4, GL_FLOAT, 0, sizeof(TLVert), (void*)offsetof(TLVert, x));
    glVertexAttribPointer(1, BGRA_, GL_UNSIGNED_BYTE, 1, sizeof(TLVert), (void*)offsetof(TLVert, diffuse));
    glVertexAttribPointer(2, BGRA_, GL_UNSIGNED_BYTE, 1, sizeof(TLVert), (void*)offsetof(TLVert, specular));
    glVertexAttribPointer(3, 2, GL_FLOAT, 0, sizeof(TLVert), (void*)offsetof(TLVert, u));
    glEnable(DEPTH_CLAMP_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGenTextures(1, &s_scratchTex);
    glGenTextures(1, &s_downTex);
    glGenFramebuffers(1, &s_downFbo);
    return true;
}

int glPickScale(int w, int h) {
    if (cfg.renderScale > 0) return cfg.renderScale > 8 ? 8 : cfg.renderScale;
    int vh = g_win.view.bottom - g_win.view.top, vw = g_win.view.right - g_win.view.left;
    int s = 1;
    while (s < 6 && (h * s < vh || w * s < vw)) s++;
    // Missions: twice the window, if that is not too much work. Shrinking it calms shimmering textures.
    if (g_inMission) while (s < 6 && (h * s < vh * 2 || w * s < vw * 2) && w * h * (s + 1) * (s + 1) <= 16000000) s++;
    return s;
}

static void texParams(GLint filter, GLint wrap) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

void rtCreate(RenderTarget& rt, int w, int h) {
    glFlushBatch();
    rt.w = w; rt.h = h; rt.scale = glPickScale(w, h);
    int pw = w * rt.scale, ph = h * rt.scale;
    glGenTextures(1, &rt.color);
    glBindTexture(GL_TEXTURE_2D, rt.color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pw, ph, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    texParams(GL_LINEAR, CLAMP_EDGE);
    glGenTextures(1, &rt.depth);
    glBindTexture(GL_TEXTURE_2D, rt.depth);
    glTexImage2D(GL_TEXTURE_2D, 0, DEPTH32F, pw, ph, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    texParams(GL_NEAREST, CLAMP_EDGE);
    glGenFramebuffers(1, &rt.fbo);
    glBindFramebuffer(FB, rt.fbo);
    glFramebufferTexture2D(FB, COLOR0, GL_TEXTURE_2D, rt.color, 0);
    glFramebufferTexture2D(FB, DEPTH_ATT, GL_TEXTURE_2D, rt.depth, 0);
    if (glCheckFramebufferStatus(FB) != FB_OK) wlog("framebuffer %dx%d incomplete", pw, ph);
    rtClearColor(rt, nullptr, 0);
    rtClearDepth(rt, nullptr, 0.f);
    wlog("render target %dx%d, drawn at %dx%d", w, h, pw, ph);
}
void rtDestroy(RenderTarget& rt) {
    if (!rt.fbo) return;
    glFlushBatch();
    glDeleteFramebuffers(1, &rt.fbo);
    glDeleteTextures(1, &rt.color);
    glDeleteTextures(1, &rt.depth);
    rt = {};
}

static void bindTarget(RenderTarget& rt) {
    glBindFramebuffer(FB, rt.fbo);
    glViewport(0, 0, rt.w * rt.scale, rt.h * rt.scale);
}
static void scissor(RenderTarget& rt, const RECT* r) {
    if (!r) { glDisable(GL_SCISSOR_TEST); return; }
    glEnable(GL_SCISSOR_TEST);
    glScissor(r->left * rt.scale, r->top * rt.scale, (r->right - r->left) * rt.scale, (r->bottom - r->top) * rt.scale);
}
void rtClearColor(RenderTarget& rt, const RECT* r, uint16_t c) {
    glFlushBatch();
    bindTarget(rt);
    scissor(rt, r);
    glColorMask(1, 1, 1, 1);
    glClearColor((c >> 11) / 31.f, ((c >> 5) & 63) / 63.f, (c & 31) / 31.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}
void rtClearDepth(RenderTarget& rt, const RECT* r, float z) {
    glFlushBatch();
    bindTarget(rt);
    scissor(rt, r);
    glDepthMask(1);
    glClearDepth(z);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

void rtReadback(RenderTarget& rt, uint8_t* bits, int pitch) {
    glFlushBatch();
    if (s_downW != rt.w || s_downH != rt.h) {
        glBindTexture(GL_TEXTURE_2D, s_downTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rt.w, rt.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        texParams(GL_NEAREST, CLAMP_EDGE);
        glBindFramebuffer(FB, s_downFbo);
        glFramebufferTexture2D(FB, COLOR0, GL_TEXTURE_2D, s_downTex, 0);
        s_downW = rt.w; s_downH = rt.h;
    }
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glBindFramebuffer(READ_FB, rt.fbo);
    glBindFramebuffer(DRAW_FB, s_downFbo);
    glBlitFramebuffer(0, 0, rt.w * rt.scale, rt.h * rt.scale, 0, 0, rt.w, rt.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(READ_FB, s_downFbo);
    static std::vector<uint32_t> tmp;
    tmp.resize(rt.w * rt.h);
    glReadPixels(0, 0, rt.w, rt.h, GL_RGBA, GL_UNSIGNED_BYTE, tmp.data());
    for (int y = 0; y < rt.h; y++) {
        const uint32_t* s = &tmp[y * rt.w];
        uint16_t* d = (uint16_t*)(bits + y * pitch);
        for (int x = 0; x < rt.w; x++) {
            uint32_t p = s[x], r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255;
            d[x] = (uint16_t)(((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255));
        }
    }
}

static inline uint32_t toRGBA(uint16_t p, PixFmt f) {
    uint32_t r, g, b;
    if (f == PF_1555) { r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31; r = r << 3 | r >> 2; g = g << 3 | g >> 2; b = b << 3 | b >> 2; }
    else if (f == PF_4444) { r = ((p >> 8) & 15) * 17; g = ((p >> 4) & 15) * 17; b = (p & 15) * 17; }
    else { r = p >> 11; g = (p >> 5) & 63; b = p & 31; r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2; }
    return r | g << 8 | b << 16 | 0xFF000000u;
}

static void quad(GLuint tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, bool shrink = false) {
    glUseProgram(shrink ? s_shrinkProg : s_quadProg);
    glBindVertexArray(s_emptyVao);
    glBindTexture(GL_TEXTURE_2D, tex);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glColorMask(1, 1, 1, 1);
    pUniform4f(shrink ? QS.dst : Q.dst, x0, y0, x1, y1);
    pUniform4f(shrink ? QS.uv : Q.uv, u0, v0, u1, v1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// The menus erase a turning mech by putting the background back pixel by pixel. "before" only shows a
// change where the mech covered the middle of a pixel, so slivers of its sharper edges stayed behind.
// Send the pixels around each change as well.
static void growChanges(std::vector<uint32_t>& px, int w, int h, const uint8_t* bits, int pitch, PixFmt fmt) {
    enum { REACH = 2 };
    static std::vector<uint32_t> old;
    old = px;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const uint32_t* o = &old[y * w + x];
        if (!*o) continue;
        if (x && y && x < w - 1 && y < h - 1 && o[-1] && o[1] && o[-w] && o[w]) continue; // inside: the edge reaches as far
        for (int v = std::max(y - REACH, 0); v <= std::min(y + REACH, h - 1); v++)
            for (int u = std::max(x - REACH, 0); u <= std::min(x + REACH, w - 1); u++)
                if (!px[v * w + u]) px[v * w + u] = toRGBA(((const uint16_t*)(bits + v * pitch))[u], fmt);
    }
}

void rtDrawPixels(RenderTarget& rt, const RECT& dst, const uint8_t* bits, int pitch, const RECT& src,
                  PixFmt fmt, const uint8_t* before, int key) {
    int w = src.right - src.left, h = src.bottom - src.top;
    if (w <= 0 || h <= 0) return;
    static std::vector<uint32_t> tmp;
    tmp.resize(w * h);
    int minX = w, minY = h, maxX = -1, maxY = -1;
    for (int y = 0; y < h; y++) {
        const uint16_t* s = (const uint16_t*)(bits + (src.top + y) * pitch) + src.left;
        const uint16_t* b = before ? (const uint16_t*)(before + (src.top + y) * pitch) + src.left : nullptr;
        uint32_t* d = &tmp[y * w];
        if (b && !memcmp(s, b, w * 2)) { memset(d, 0, w * 4); continue; }
        for (int x = 0; x < w; x++) {
            if ((b && s[x] == b[x]) || (key >= 0 && s[x] == key)) { d[x] = 0; continue; }
            d[x] = toRGBA(s[x], fmt);
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (y < minY) minY = y;
            maxY = y;
        }
    }
    if (maxX < 0) return;
    if (before && !g_inMission) { // "before" always comes with the whole picture
        growChanges(tmp, w, h, bits, pitch, fmt);
        minX = minY = 0; maxX = w - 1; maxY = h - 1;
    }
    glFlushBatch();
    int uw = maxX - minX + 1, uh = maxY - minY + 1;
    glBindTexture(GL_TEXTURE_2D, s_scratchTex);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, w);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, uw, uh, 0, GL_RGBA, GL_UNSIGNED_BYTE, &tmp[minY * w + minX]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    // Smooth only when an opaque image is being stretched (movies); masks need hard edges.
    bool stretched = dst.right - dst.left != w || dst.bottom - dst.top != h;
    texParams(stretched && !before && key < 0 ? GL_LINEAR : GL_NEAREST, CLAMP_EDGE);
    bindTarget(rt);
    float sx = float(dst.right - dst.left) / w, sy = float(dst.bottom - dst.top) / h;
    float x0 = dst.left + minX * sx, x1 = dst.left + (maxX + 1) * sx, y0 = dst.top + minY * sy, y1 = dst.top + (maxY + 1) * sy;
    quad(s_scratchTex, x0 / rt.w * 2 - 1, y0 / rt.h * 2 - 1, x1 / rt.w * 2 - 1, y1 / rt.h * 2 - 1, 0, 0, 1, 1);
}

void rtBlit(RenderTarget& dst, const RECT& dr, RenderTarget& src, const RECT& sr) {
    glFlushBatch();
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glBindFramebuffer(READ_FB, src.fbo);
    glBindFramebuffer(DRAW_FB, dst.fbo);
    int a = src.scale, b = dst.scale;
    glBlitFramebuffer(sr.left * a, sr.top * a, sr.right * a, sr.bottom * a, dr.left * b, dr.top * b, dr.right * b, dr.bottom * b,
                      GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

static void saveShot(RenderTarget& rt) {
    static double last; static int n;
    if (cfg.shotSeconds <= 0 || nowSeconds() - last < cfg.shotSeconds) return;
    last = nowSeconds();
    int w = rt.w * rt.scale, h = rt.h * rt.scale;
    std::vector<uint8_t> px(w * h * 4);
    glBindFramebuffer(READ_FB, rt.fbo);
    glReadPixels(0, 0, w, h, BGRA_, GL_UNSIGNED_BYTE, px.data());
    char p[MAX_PATH];
    sprintf_s(p, "%smw3wrap_%03d.bmp", g_dir, n++ % 200);
    FILE* f = nullptr;
    if (fopen_s(&f, p, "wb") || !f) return;
    BITMAPFILEHEADER fh = { 0x4D42, DWORD(54 + px.size()), 0, 0, 54 };
    BITMAPINFOHEADER ih = { 40, w, -h, 1, 32 };
    fwrite(&fh, 1, 14, f); fwrite(&ih, 1, 40, f); fwrite(px.data(), 1, px.size(), f);
    fclose(f);
}

void rtPresent(RenderTarget& rt) {
    glFlushBatch();
    saveShot(rt);
    glBindFramebuffer(FB, 0);
    int cw = g_win.clientW, ch = g_win.clientH;
    if (cw <= 0 || ch <= 0) return;
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glViewport(0, g_win.hiddenRows, cw, ch); // OpenGL counts from the bottom
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    const RECT& v = g_win.view;
    glBindTexture(GL_TEXTURE_2D, rt.color);
    texParams(GL_LINEAR, CLAMP_EDGE);
    quad(rt.color, v.left * 2.f / cw - 1, 1 - v.top * 2.f / ch, v.right * 2.f / cw - 1, 1 - v.bottom * 2.f / ch, 0, 0, 1, 1,
         rt.w * rt.scale > v.right - v.left || rt.h * rt.scale > v.bottom - v.top);
    SwapBuffers(s_dc);
}

// ---- textures ----
void texUpload(unsigned& id, int w, int h, const uint8_t* bits, int pitch, PixFmt fmt) {
    glFlushBatch();
    if (!id) glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 2);
    if (fmt == PF_565) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, US565, bits);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, BGRA_, fmt == PF_1555 ? US1555R : US4444R, bits);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    if (cfg.mipmaps) {
        glGenerateMipmap(GL_TEXTURE_2D);
        if (cfg.anisotropy > 1) glTexParameterf(GL_TEXTURE_2D, MAX_ANISO, (float)cfg.anisotropy);
    } else glTexParameteri(GL_TEXTURE_2D, MAX_LEVEL, 0);
}
void texDelete(unsigned& id) {
    if (id) { glFlushBatch(); glDeleteTextures(1, &id); id = 0; }
}

// ---- 3D drawing: fans and strips become triangle lists so runs of equal state share a draw ----
static std::vector<TLVert> s_batch;
static GlState s_bs;
static RenderTarget s_brt;
static GLenum s_bprim;

static GLenum blendFactor(int b, bool src) {
    switch (b) {
    case D3DBLEND_ZERO: return GL_ZERO;
    case D3DBLEND_SRCCOLOR: return GL_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return GL_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return GL_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return GL_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return GL_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return GL_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return GL_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return GL_SRC_ALPHA_SATURATE;
    case D3DBLEND_BOTHSRCALPHA: return src ? GL_SRC_ALPHA : GL_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_BOTHINVSRCALPHA: return src ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA;
    default: return GL_ONE;
    }
}

void glFlushBatch() {
    if (s_batch.empty()) return;
    const GlState& s = s_bs;
    bindTarget(s_brt);
    scissor(s_brt, IsRectEmpty(&s.clip) ? nullptr : &s.clip);
    glUseProgram(s_prog);
    glUniform2f(U.size, (float)s_brt.w, (float)s_brt.h);
    glUniform1i(U.hasTex, s.texture != 0);
    glUniform3i(U.cop, s.colorOp, s.colorArg1, s.colorArg2);
    glUniform3i(U.aop, s.alphaOp, s.alphaArg1, s.alphaArg2);
    glUniform1i(U.fog, s.fog);
    glUniform3f(U.fogColor, ((s.fogColor >> 16) & 255) / 255.f, ((s.fogColor >> 8) & 255) / 255.f, (s.fogColor & 255) / 255.f);
    glUniform1i(U.spec, s.specular);
    glUniform1i(U.atest, s.alphaTest ? s.alphaFunc : 0);
    glUniform1f(U.aref, s.alphaRef / 255.f);
    if (s.texture) {
        glBindTexture(GL_TEXTURE_2D, s.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, s.linear ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, !s.linear ? GL_NEAREST : cfg.mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, s.addressU == D3DTADDRESS_CLAMP ? CLAMP_EDGE : s.addressU == D3DTADDRESS_MIRROR ? 0x8370 : GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, s.addressV == D3DTADDRESS_CLAMP ? CLAMP_EDGE : s.addressV == D3DTADDRESS_MIRROR ? 0x8370 : GL_REPEAT);
    }
    if (s.zEnable) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_NEVER + (s.zFunc ? s.zFunc - 1 : 7)); }
    else glDisable(GL_DEPTH_TEST);
    glDepthMask(s.zWrite ? 1 : 0);
    if (s.blend) { glEnable(GL_BLEND); glBlendFunc(blendFactor(s.src, true), blendFactor(s.dst, false)); }
    else glDisable(GL_BLEND);
    if (s.cull == D3DCULL_NONE) glDisable(GL_CULL_FACE);
    else { glEnable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(s.cull == D3DCULL_CCW ? GL_CCW : GL_CW); }
    glPolygonMode(GL_FRONT_AND_BACK, s.fill == D3DFILL_WIREFRAME ? GL_LINE : s.fill == D3DFILL_POINT ? GL_POINT : GL_FILL);
    glColorMask(1, 1, 1, 0);
    glLineWidth((float)s_brt.scale);
    glPointSize((float)s_brt.scale);
    glBindVertexArray(s_vao);
    glBindBuffer(ARRAY_BUF, s_vbo);
    glBufferData(ARRAY_BUF, s_batch.size() * sizeof(TLVert), s_batch.data(), STREAM_DRAW_);
    glDrawArrays(s_bprim, 0, (GLsizei)s_batch.size());
    s_batch.clear();
}

static bool sameState(const GlState& a, const GlState& b) { return !memcmp(&a, &b, sizeof a); }

static void tri(const TLVert& a, const TLVert& b, const TLVert& c, bool flat) {
    s_batch.push_back(a); s_batch.push_back(b); s_batch.push_back(c);
    if (flat) {
        TLVert* t = &s_batch[s_batch.size() - 3];
        t[1].diffuse = t[2].diffuse = t[0].diffuse;
        // specular alpha is the fog factor and stays interpolated
        for (int i = 1; i < 3; i++) t[i].specular = (t[i].specular & 0xFF000000u) | (t[0].specular & 0xFFFFFFu);
    }
}

void glDraw(RenderTarget& rt, const GlState& s, D3DPRIMITIVETYPE type, const TLVert* v, int n) {
    GLenum prim = type == D3DPT_POINTLIST ? GL_POINTS : type == D3DPT_LINELIST || type == D3DPT_LINESTRIP ? GL_LINES : GL_TRIANGLES;
    if (!s_batch.empty() && (prim != s_bprim || rt.fbo != s_brt.fbo || !sameState(s, s_bs) || s_batch.size() > 30000)) glFlushBatch();
    s_bprim = prim; s_bs = s; s_brt = rt;
    bool f = s.flat != 0;
    switch (type) {
    case D3DPT_POINTLIST: s_batch.insert(s_batch.end(), v, v + n); break;
    case D3DPT_LINELIST: s_batch.insert(s_batch.end(), v, v + (n & ~1)); break;
    case D3DPT_LINESTRIP: for (int i = 0; i + 1 < n; i++) { s_batch.push_back(v[i]); s_batch.push_back(v[i + 1]); } break;
    case D3DPT_TRIANGLELIST: for (int i = 0; i + 2 < n; i += 3) tri(v[i], v[i + 1], v[i + 2], f); break;
    case D3DPT_TRIANGLESTRIP: for (int i = 0; i + 2 < n; i++) (i & 1) ? tri(v[i], v[i + 2], v[i + 1], f) : tri(v[i], v[i + 1], v[i + 2], f); break;
    case D3DPT_TRIANGLEFAN: for (int i = 1; i + 1 < n; i++) tri(v[i], v[i + 1], v[0], f); break;
    default: LOG_ONCE("unknown primitive type %d", type);
    }
}
