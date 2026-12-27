// smaa.cpp - SMAA anti-aliasing for Stranger's Wrath HD (SWSE plugin).
//
// The game draws the scene, ends it with a "glare" pass, draws the HUD on top,
// and as the very last step copies the picture to the window - with FXAA in that
// copy, so the HUD is smoothed too. SMAA has its place between the glare pass and
// the HUD. The game keeps its current pixel shader at a fixed address; SWSE tells
// us of every texture bind. The first bind after the glare shader is gone is the
// moment: nothing of the HUD is there yet. No game code is changed.
//
// SMAA itself is the reference implementation, see SMAA-LICENSE.txt.

#include "swse_plugin_api.h"
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "AreaTex.h"
#include "SearchTex.h"
#include "smaa_shader.h"

#define GAME_STAMP     0x508AA980u
#define RVA_SHADER     0x403010u         // -> the pixel shader in use
#define RVA_GLARE_A    0x3F7C5Cu         // the two glare shaders: one leaves brightness in alpha, for FXAA
#define RVA_GLARE_B    0x3F7D24u
#define RVA_BACK       0x635850u         // -> the picture's surface, as the game knows it
#define RVA_MAP_MASK   0x64CA30u         // surfaces by address -> the OpenGL side (0x6B1C80)
#define RVA_MAP        0x64CA3Cu
#define RVA_AA         0x5D54C0u         // antialiasing: 0 none, 1 FXAA, 2..4 supersampling

typedef uint32_t u32;
static SWSEPluginHandle      g_self;
static const SWSELogAPI*     g_log;
static const SWSEConsoleAPI* g_con;
static const SWSEMemoryAPI*  g_mem;
static const SWSEModsAPI*    g_mods;
static const SWSEGLAPI*      g_gl;
static u32   g_base;
static bool  g_glare, g_done, g_dead;    // this frame: glare seen, smoothed; for good: cannot run here
static bool  g_ultra, g_half, g_edges;   // settings
static bool  g_fxaaOff;                  // we switched the game's own off
static u32   g_frames, g_ran;            // over the last while, for `smaa`
static u32   g_ranLast, g_framesLast;
static char  g_why[200] = "waiting for a level";
static float g_ms = -1;

// ---- OpenGL beyond 1.1 ----------------------------------------------------------
#define GLF(X) \
    X(void,   glActiveTexture, (GLenum)) X(void, glUseProgram, (GLuint)) X(GLuint, glCreateShader, (GLenum)) \
    X(void,   glShaderSource, (GLuint, GLsizei, const char* const*, const GLint*)) X(void, glCompileShader, (GLuint)) \
    X(void,   glGetShaderiv, (GLuint, GLenum, GLint*)) X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, char*)) \
    X(GLuint, glCreateProgram, (void)) X(void, glAttachShader, (GLuint, GLuint)) X(void, glLinkProgram, (GLuint)) \
    X(void,   glGetProgramiv, (GLuint, GLenum, GLint*)) X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei*, char*)) \
    X(GLint,  glGetUniformLocation, (GLuint, const char*)) X(void, glUniform1i, (GLint, GLint)) \
    X(void,   glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) X(void, glDeleteProgram, (GLuint)) X(void, glDeleteShader, (GLuint)) \
    X(void,   glGenFramebuffers, (GLsizei, GLuint*)) X(void, glBindFramebuffer, (GLenum, GLuint)) X(void, glDeleteFramebuffers, (GLsizei, const GLuint*)) \
    X(void,   glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) X(GLenum, glCheckFramebufferStatus, (GLenum)) \
    X(void,   glBindBuffer, (GLenum, GLuint)) X(void, glBindSampler, (GLuint, GLuint)) X(void, glGenSamplers, (GLsizei, GLuint*)) \
    X(void,   glSamplerParameteri, (GLuint, GLenum, GLint)) X(void, glDeleteSamplers, (GLsizei, const GLuint*))
#define GLO(X) X(void, glGenQueries, (GLsizei, GLuint*)) \
    X(void, glQueryCounter, (GLuint, GLenum)) X(void, glGetQueryObjectuiv, (GLuint, GLenum, GLuint*)) X(void, glGetQueryObjectui64v, (GLuint, GLenum, unsigned long long*)) \
    X(void, glBlendEquationSeparate, (GLenum, GLenum)) X(void, glDeleteQueries, (GLsizei, const GLuint*))
#define DECL(r, n, a) typedef r (APIENTRY* n##_t) a; static n##_t p_##n;
GLF(DECL) GLO(DECL)
enum { TEX0 = 0x84C0, ACTIVE = 0x84E0, FBO = 0x8D40, DRAW_FBO = 0x8CA9, READ_FBO = 0x8CA8, DRAW_BIND = 0x8CA6, READ_BIND = 0x8CAA, COLOR0 = 0x8CE0,
       COMPLETE = 0x8CD5, CURPROG = 0x8B8D, SAMPLER_BIND = 0x8919, CLAMP_EDGE = 0x812F, MAX_LEVEL = 0x813D, RG8 = 0x822B, RG = 0x8227, R8 = 0x8229,
       UNPACK_BUF = 0x88EC, UNPACK_BIND = 0x88EF, FRAG = 0x8B30, VERT = 0x8B31, COMPILED = 0x8B81, LINKED = 0x8B82, SRGB = 0x8DB9,
       TIMESTAMP = 0x8E28, QRESULT = 0x8866, QREADY = 0x8867 };

static GLuint g_prog[4], g_fbo, g_area, g_search, g_color, g_edge, g_weight, g_linear;   // programs: edges, weights, blend, show edges
static GLint  g_metrics[4];
static int    g_w, g_h;

// ---- how long the graphics card takes, step by step ------------------------------------
enum { M_START, M_EDGES, M_WEIGHTS, M_BLEND, M_WRITE, M_END, N_MARK };   // M_END: the game's frame is complete
#define RING 6
static struct { GLuint q[N_MARK]; bool set[N_MARK], out; float dt; u32 frame; } g_t[RING];
static u32    g_frameNo;
static unsigned long long g_lastEnd; static u32 g_lastEndFrame;
static int    g_slow; static DWORD g_slowFrom; static bool g_paused; static int g_after;   // slow frames; given up; frames still to report

static bool Timers() { return p_glQueryCounter && p_glGenQueries && p_glGetQueryObjectui64v && p_glGetQueryObjectuiv; }
static void Mark(int m) {
    if (!Timers()) return;
    auto& t = g_t[g_frameNo % RING];
    if (!t.q[0]) p_glGenQueries(N_MARK, t.q);
    p_glQueryCounter(t.q[m], TIMESTAMP); t.set[m] = true;
}
static void Collect() {                                      // whatever has come back; never waits
    for (int k = 1; k <= RING; k++) {                        // oldest first
        auto& t = g_t[(g_frameNo + k) % RING];
        if (!t.out) continue;
        GLuint ready = 0; p_glGetQueryObjectuiv(t.q[M_END], QREADY, &ready);
        if (!ready) return;
        unsigned long long v[N_MARK] = { 0 };
        for (int m = 0; m < N_MARK; m++) if (t.set[m]) p_glGetQueryObjectui64v(t.q[m], QRESULT, &v[m]);
        float prev = g_lastEndFrame + 1 == t.frame && t.set[M_START] ? (v[M_START] - g_lastEnd) / 1e6f : -1, whole = g_lastEndFrame + 1 == t.frame ? (v[M_END] - g_lastEnd) / 1e6f : -1;
        if (t.set[M_START] && t.set[M_WRITE]) {
            float ms = (v[M_WRITE] - v[M_START]) / 1e6f; g_ms = g_ms < 0 ? ms : g_ms * 0.9f + ms * 0.1f;
            if (t.dt > 300 || ms > 100 || whole > 300)
                SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "slow frame on the card: %.0f ms; scene %.1f, smaa edges %.1f, weights %.1f, blend %.1f, write %.1f, HUD and the rest %.1f", whole, prev,
                          (v[M_EDGES] - v[M_START]) / 1e6f, (v[M_WEIGHTS] - v[M_EDGES]) / 1e6f, (v[M_BLEND] - v[M_WEIGHTS]) / 1e6f, (v[M_WRITE] - v[M_BLEND]) / 1e6f, (v[M_END] - v[M_WRITE]) / 1e6f);
        } else if (g_after > 0) { g_after--; SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "without smaa: %.1f ms on the card", whole); }
        g_lastEnd = v[M_END]; g_lastEndFrame = t.frame;
        t.out = false; for (bool& b : t.set) b = false;
    }
}

static void Fail(const char* what, const char* detail) {
    g_dead = true;
    snprintf(g_why, sizeof(g_why), "%s%s%.120s", what, detail[0] ? ": " : "", detail);
    SWSE_Logf(g_log, g_self, SWSE_LOG_ERROR, "smaa cannot run: %s", g_why);
}

static GLuint Shader(GLenum type, const char* body) {
    const char* src[24]; int n = 0;
    src[n++] = "#version 130\n";
    src[n++] = g_ultra ? "#define SMAA_PRESET_ULTRA\n" : "#define SMAA_PRESET_HIGH\n";
    src[n++] = "uniform vec4 metrics;\n#define SMAA_RT_METRICS metrics\n#define SMAA_GLSL_3\n";
    src[n++] = type == VERT ? "#define SMAA_INCLUDE_PS 0\n" : "#define SMAA_INCLUDE_VS 0\n";
    for (size_t i = 0; i < sizeof(kSmaa) / sizeof(kSmaa[0]); i++) src[n++] = kSmaa[i];
    src[n++] = "\n"; src[n++] = body;
    GLuint s = p_glCreateShader(type); GLint ok = 0;
    p_glShaderSource(s, n, src, NULL); p_glCompileShader(s); p_glGetShaderiv(s, COMPILED, &ok);
    if (!ok) { char l[300] = ""; p_glGetShaderInfoLog(s, sizeof(l), NULL, l); Fail("a shader did not compile", l); }
    return s;
}
static GLuint Program(const char* vs, const char* fs, const char* t0, const char* t1, const char* t2) {
    if (g_dead) return 0;
    GLuint v = Shader(VERT, vs), f = Shader(FRAG, fs), p = p_glCreateProgram(); GLint ok = 0;
    p_glAttachShader(p, v); p_glAttachShader(p, f); p_glLinkProgram(p); p_glDeleteShader(v); p_glDeleteShader(f);
    p_glGetProgramiv(p, LINKED, &ok);
    if (!ok && !g_dead) { char l[300] = ""; p_glGetProgramInfoLog(p, sizeof(l), NULL, l); Fail("a shader did not link", l); }
    if (g_dead) { p_glDeleteProgram(p); return 0; }
    p_glUseProgram(p);
    const char* t[3] = { t0, t1, t2 };
    for (int i = 0; i < 3; i++) if (t[i]) p_glUniform1i(p_glGetUniformLocation(p, t[i]), i);
    return p;
}
static void Programs() {
    for (int i = 0; i < 4; i++) if (g_prog[i]) { p_glDeleteProgram(g_prog[i]); g_prog[i] = 0; }
#define POS "void main() { gl_Position = vec4(gl_Vertex.xy, 0.0, 1.0); uv = gl_Vertex.xy * 0.5 + 0.5; "
    g_prog[0] = Program("varying vec2 uv; varying vec4 o[3];\n" POS "SMAAEdgeDetectionVS(uv, o); }",
        g_ultra ? "varying vec2 uv; varying vec4 o[3]; uniform sampler2D a;\nvoid main() { gl_FragColor = vec4(SMAAColorEdgeDetectionPS(uv, o, a), 0.0, 0.0); }"
                : "varying vec2 uv; varying vec4 o[3]; uniform sampler2D a;\nvoid main() { gl_FragColor = vec4(SMAALumaEdgeDetectionPS(uv, o, a), 0.0, 0.0); }", "a", NULL, NULL);
    g_prog[1] = Program("varying vec2 uv, px; varying vec4 o[3];\n" POS "SMAABlendingWeightCalculationVS(uv, px, o); }",
        "varying vec2 uv, px; varying vec4 o[3]; uniform sampler2D a, b, c;\nvoid main() { gl_FragColor = SMAABlendingWeightCalculationPS(uv, px, o, a, b, c, vec4(0.0)); }", "a", "b", "c");
    g_prog[2] = Program("varying vec2 uv; varying vec4 o;\n" POS "SMAANeighborhoodBlendingVS(uv, o); }",
        "varying vec2 uv; varying vec4 o; uniform sampler2D a, b;\nvoid main() { gl_FragColor = SMAANeighborhoodBlendingPS(uv, o, a, b); }", "a", "b", NULL);
    g_prog[3] = Program("varying vec2 uv;\n" POS "}", "varying vec2 uv; uniform sampler2D a;\nvoid main() { gl_FragColor = texelFetch(a, ivec2(gl_FragCoord.xy), 0); }", "a", NULL, NULL);
    for (int i = 0; i < 4; i++) g_metrics[i] = g_prog[i] ? p_glGetUniformLocation(g_prog[i], "metrics") : -1;
}

static GLuint Tex(GLenum fmt, int w, int h, GLenum in, const void* data, GLint filter) {
    GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, in, GL_UNSIGNED_BYTE, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, CLAMP_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, CLAMP_EDGE);
    glTexParameteri(GL_TEXTURE_2D, MAX_LEVEL, 0);
    return t;
}
static void Drop(GLuint* t) { if (*t) glDeleteTextures(1, t); *t = 0; }
static void SizeOff() { Drop(&g_color); Drop(&g_edge); Drop(&g_weight); g_w = g_h = 0; }

static bool Ready(int w, int h) {                            // our textures and programs; state is saved by the caller
    if (!p_glUseProgram) {
#define GET(r, n, a) p_##n = (n##_t)g_gl->GetProc(#n);
#define NEED(r, n, a) if (!p_##n) { Fail("this graphics driver has no " #n, ""); return false; }
        GLF(GET) GLO(GET) GLF(NEED)
    }
    if (!g_prog[0]) { Programs(); if (g_dead) return false; }
    if (!g_area || g_w != w || g_h != h) {
        GLint buf = 0; glGetIntegerv(UNPACK_BIND, &buf);
        if (buf) p_glBindBuffer(UNPACK_BUF, 0);
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        if (!g_area) {
            g_area = Tex(RG8, AREATEX_WIDTH, AREATEX_HEIGHT, RG, areaTexBytes, GL_LINEAR);
            g_search = Tex(R8, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, GL_RED, searchTexBytes, GL_NEAREST);
            p_glGenFramebuffers(1, &g_fbo);
            p_glGenSamplers(1, &g_linear);                   // for reading the game's picture, whatever its own settings
            p_glSamplerParameteri(g_linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR); p_glSamplerParameteri(g_linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            p_glSamplerParameteri(g_linear, GL_TEXTURE_WRAP_S, CLAMP_EDGE); p_glSamplerParameteri(g_linear, GL_TEXTURE_WRAP_T, CLAMP_EDGE);
        }
        if (g_w != w || g_h != h) {
            SizeOff();
            while (glGetError() != GL_NO_ERROR) {}
            g_color = Tex(GL_RGBA8, w, h, GL_RGBA, NULL, GL_LINEAR); g_edge = Tex(RG8, w, h, RG, NULL, GL_LINEAR); g_weight = Tex(GL_RGBA8, w, h, GL_RGBA, NULL, GL_LINEAR);
            g_w = w; g_h = h;
            if (glGetError() != GL_NO_ERROR) Fail("not enough video memory", "");
        }
        glPopClientAttrib();
        if (buf) p_glBindBuffer(UNPACK_BUF, buf);
    }
    return !g_dead;
}

static bool Target(GLuint tex) {
    p_glFramebufferTexture2D(FBO, COLOR0, GL_TEXTURE_2D, tex, 0);
    return p_glCheckFramebufferStatus(FBO) == COMPLETE;
}
static void Pass(int p, GLuint t0, GLuint t1, GLuint t2) {
    p_glUseProgram(g_prog[p]); p_glUniform4f(g_metrics[p], 1.0f / g_w, 1.0f / g_h, (float)g_w, (float)g_h);
    const GLuint t[3] = { t0, t1, t2 };
    for (int i = 2; i >= 0; i--) if (t[i]) { p_glActiveTexture(TEX0 + i); glBindTexture(GL_TEXTURE_2D, t[i]); }
    glBegin(GL_TRIANGLES); glVertex2f(-1, -1); glVertex2f(3, -1); glVertex2f(-1, 3); glEnd();
}

static void Smooth(GLuint back, int w, int h) {
    GLint draw = 0, read = 0, prog = 0, active = TEX0, tex[3], samp[3] = { 0, 0, 0 };
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glGetIntegerv(DRAW_BIND, &draw); glGetIntegerv(READ_BIND, &read); glGetIntegerv(CURPROG, &prog); glGetIntegerv(ACTIVE, &active);
    if (!p_glActiveTexture) p_glActiveTexture = (glActiveTexture_t)g_gl->GetProc("glActiveTexture");
    if (!p_glBindSampler) p_glBindSampler = (glBindSampler_t)g_gl->GetProc("glBindSampler");
    if (!p_glActiveTexture) { Fail("this graphics driver has no glActiveTexture", ""); glPopAttrib(); return; }
    for (int i = 2; i >= 0; i--) {
        p_glActiveTexture(TEX0 + i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex[i]);
        if (p_glBindSampler) { glGetIntegerv(SAMPLER_BIND, &samp[i]); if (samp[i]) p_glBindSampler(i, 0); }
    }
    while (glGetError() != GL_NO_ERROR) {}
    if (Ready(w, h)) {
        static const GLenum off[] = { GL_BLEND, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_ALPHA_TEST, GL_COLOR_LOGIC_OP, GL_DITHER, SRGB, GL_POLYGON_STIPPLE,
            GL_CLIP_PLANE0, GL_CLIP_PLANE1, GL_CLIP_PLANE2, GL_CLIP_PLANE3, GL_CLIP_PLANE4, GL_CLIP_PLANE5 };
        for (size_t i = 0; i < sizeof(off) / sizeof(off[0]); i++) glDisable(off[i]);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); glColorMask(1, 1, 1, 1); glDepthMask(0); glViewport(0, 0, w, h); glClearColor(0, 0, 0, 0);
        Mark(M_START);
        p_glBindFramebuffer(FBO, g_fbo);
        glDrawBuffer(COLOR0); glReadBuffer(COLOR0);
        if (!Target(back)) Fail("the game's picture cannot be written to", "");
        else {
            // The picture is read by drawing from it, as the game does. Copying it out (glCopyTexSubImage2D)
            // took 1.6 seconds now and then on an RTX 5080: the driver, not the amount of work.
            Target(g_edge); glClear(GL_COLOR_BUFFER_BIT); p_glBindSampler(0, g_linear); Pass(0, back, 0, 0); p_glBindSampler(0, 0); Mark(M_EDGES);
            Target(g_weight); glClear(GL_COLOR_BUFFER_BIT); Pass(1, g_edge, g_area, g_search); Mark(M_WEIGHTS);
            Target(g_color); p_glBindSampler(0, g_linear); Pass(2, back, g_weight, 0); p_glBindSampler(0, 0); Mark(M_BLEND);
            Target(back); glColorMask(1, 1, 1, 0);           // its alpha is not ours
            if (g_half) { glEnable(GL_SCISSOR_TEST); glScissor(w / 2, 0, w - w / 2, h); }
            Pass(3, g_edges ? g_edge : g_color, 0, 0);
            if (g_half) { glScissor(w / 2 - 1, 0, 2, h); glClearColor(1, 1, 1, 0); glClear(GL_COLOR_BUFFER_BIT); }
        }
        Mark(M_WRITE);
        Target(0);
    }
    if (p_glBindFramebuffer) { p_glBindFramebuffer(DRAW_FBO, draw); p_glBindFramebuffer(READ_FBO, read); }
    if (p_glUseProgram) p_glUseProgram(prog);
    for (int i = 2; i >= 0; i--) { p_glActiveTexture(TEX0 + i); glBindTexture(GL_TEXTURE_2D, tex[i]); if (p_glBindSampler) p_glBindSampler(i, samp[i]); }
    glPopAttrib();                                           // draw and read buffer belong to the framebuffer bound now
    p_glActiveTexture(active);
    if (glGetError() != GL_NO_ERROR && !g_dead) while (glGetError() != GL_NO_ERROR) {}
}

// ---- finding the moment and the picture --------------------------------------------
static bool R(u32 a, u32* v) { return g_mem->Read(a, v, 4) == SWSE_OK; }

static GLuint Picture(int* w, int* h) {                      // the game's own lookup, 0x6B1C80
    u32 key, mask, map, n, k, sw, sh, id;
    if (!R(g_base + RVA_BACK, &key) || !key || !R(g_base + RVA_MAP_MASK, &mask) || !R(g_base + RVA_MAP, &map) || !map) return 0;
    u32 x = key >> 6 ^ key; x = x >> 4 ^ key; x = x >> 4 ^ key; x = (x >> 3 ^ key) & mask;
    if (!R(map + x * 4, &n)) return 0;
    for (int i = 0; n && i < 200; i++) {
        if (!R(n, &k)) return 0;
        if (k == key) {
            if (!R(n - 4 + 0x2C, &sw) || !R(n - 4 + 0x30, &sh) || !R(n - 4 + 0x50, &id)) return 0;
            if (sw < 64 || sh < 64 || sw > 16384 || sh > 16384 || !id) return 0;
            *w = (int)sw; *h = (int)sh;
            return id;
        }
        if (!R(n + 4, &n)) return 0;
    }
    return 0;
}

// Thousands of times a frame: two reads and out.
static void SWSE_CALL OnBind(uint32_t, uint32_t, void*) {
    if (g_done || !g_base) return;
    u32 s = *(volatile u32*)(uintptr_t)(g_base + RVA_SHADER);
    if (s == g_base + RVA_GLARE_A || s == g_base + RVA_GLARE_B) { g_glare = true; return; }
    if (!g_glare) return;
    g_done = true;
    if (g_dead || g_paused) return;
    int w = 0, h = 0; u32 aa = 0;
    if (R(g_base + RVA_AA, &aa) && aa > 1 && aa <= 4) { lstrcpynA(g_why, "waiting: the game's own supersampling is on (antialiasing=2 or more)", sizeof(g_why)); return; }
    GLuint id = Picture(&w, &h);
    if (!id || !glIsTexture(id)) { lstrcpynA(g_why, "the game's picture was not found", sizeof(g_why)); return; }
    Smooth(id, w, h);
    if (!g_dead) { g_ran++; snprintf(g_why, sizeof(g_why), "%dx%d", w, h); }
}

static void Fxaa(bool ours) {                                // off while we do the work, back when we stop
    u32 v = 0;
    if (!R(g_base + RVA_AA, &v)) return;
    if (ours && v == 1) { v = 0; if (g_mem->Write(g_base + RVA_AA, &v, 4) == SWSE_OK) g_fxaaOff = true; }
    else if (!ours && g_fxaaOff && v == 0) { v = 1; g_mem->Write(g_base + RVA_AA, &v, 4); g_fxaaOff = false; }
}

static void SWSE_CALL OnTick(const SWSEFrameInfo* f, void*) {
    static DWORD at;
    g_frames++;
    if (Timers()) { auto& t = g_t[g_frameNo % RING]; if (!t.out && g_done) { Mark(M_END); t.dt = f->dtMs; t.frame = g_frameNo; t.out = true; } Collect(); }
    g_frameNo++;
    // Something makes frames take over a second on some cards. Three of those within half a minute: stop.
    if (f->dtMs > 700 && f->dtMs < 5000 && g_done && !g_paused && !g_dead && f->levelUp) {
        if (!g_slow || f->tickMs - g_slowFrom > 30000) { g_slow = 0; g_slowFrom = f->tickMs; }
        if (++g_slow >= 3) {
            g_paused = true; g_after = 5;
            SWSE_Logf(g_log, g_self, SWSE_LOG_WARN, "smaa switched itself off: three very slow frames");
            SWSE_Printf(g_con, g_self, "smaa: switched itself off after three very slow frames - `smaa again` starts it");
        }
    }
    if (f->tickMs - at >= 1000) { at = f->tickMs; g_framesLast = g_frames; g_ranLast = g_ran; g_frames = g_ran = 0; }
    // Menus have no glare pass: there the game's own FXAA goes on, as it does if we cannot run.
    static int idle; idle = g_done ? 0 : idle + 1;
    if (g_dead || g_paused || idle > 30) Fxaa(false); else if (g_done) Fxaa(true);
    g_glare = g_done = false;
}

// ---- settings and commands ----------------------------------------------------------
static void Load() {
    char dir[260], path[300], line[200];
    g_ultra = false;
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\smaa.txt", dir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) { char k[32], v[32]; if (sscanf(line, " %31[a-z] = %31s", k, v) == 2 && !lstrcmpiA(k, "quality")) g_ultra = !lstrcmpiA(v, "ultra"); }
    fclose(f);
}
static void Quality(bool ultra) {                            // new programs on the next frame
    if (ultra == g_ultra) return;
    g_ultra = ultra; g_ms = -1;
    if (p_glDeleteProgram && wglGetCurrentContext()) for (int i = 0; i < 4; i++) if (g_prog[i]) { p_glDeleteProgram(g_prog[i]); g_prog[i] = 0; }
}
static void SWSE_CALL Cmd(int32_t argc, const char* const* argv, void*) {
    const char* c = argc > 1 ? argv[1] : "";
    if (!lstrcmpiA(c, "half"))       { g_half = !g_half; SWSE_Printf(g_con, g_self, g_half ? "smaa: only the right half of the picture now - `smaa half` again for all of it" : "smaa: the whole picture"); return; }
    if (!lstrcmpiA(c, "edges"))      { g_edges = !g_edges; SWSE_Printf(g_con, g_self, g_edges ? "smaa: showing the edges it found - `smaa edges` again to stop" : "smaa: back to the picture"); return; }
    if (!lstrcmpiA(c, "high") || !lstrcmpiA(c, "ultra")) { Quality(!lstrcmpiA(c, "ultra")); SWSE_Printf(g_con, g_self, "smaa: %s for this session - smaa.txt keeps it", g_ultra ? "ultra" : "high"); return; }
    if (!lstrcmpiA(c, "again")) { g_paused = false; g_slow = 0; SWSE_Printf(g_con, g_self, "smaa: started again"); return; }
    if (*c) { SWSE_Printf(g_con, g_self, "smaa | smaa half | smaa edges | smaa high | smaa ultra"); return; }
    if (g_paused) SWSE_Printf(g_con, g_self, "smaa: switched itself off after three very slow frames - `smaa again` starts it");
    else if (g_dead) SWSE_Printf(g_con, g_self, "smaa: cannot run - %s", g_why);
    else if (g_ranLast || g_ran) {
        char t[60] = ""; if (g_ms >= 0) snprintf(t, sizeof(t), ", %.2f ms per frame on the graphics card", g_ms);
        SWSE_Printf(g_con, g_self, "smaa: on, %s, %s, %u of the last %u frames%s", g_ultra ? "ultra" : "high", g_why, g_ranLast, g_framesLast, t);
        if (g_fxaaOff) SWSE_Printf(g_con, g_self, "  the game's FXAA is off meanwhile, so the HUD stays sharp");
    } else SWSE_Printf(g_con, g_self, "smaa: on, but not at work - %s", g_why[0] >= '0' && g_why[0] <= '9' ? "no 3D scene right now" : g_why);
}

static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    SWSEGameInfo gi; memset(&gi, 0, sizeof(gi)); gi.size = sizeof(gi);
    if (g_mem->GameInfo(&gi) != SWSE_OK || gi.timeDateStamp != GAME_STAMP) { SWSE_Msg(msg, len, "smaa: this is not the Steam build it knows - left off"); return 0; }
    g_base = gi.imageBase; g_glare = g_done = g_dead = g_paused = false; g_slow = g_after = 0;
    Load();
    SWSE_Msg(msg, len, "SMAA on - `smaa` shows how it is doing, `smaa half` compares");
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) {
    Fxaa(false);
    if (wglGetCurrentContext()) {
        SizeOff(); Drop(&g_area); Drop(&g_search);
        for (int i = 0; i < 4; i++) if (g_prog[i]) { p_glDeleteProgram(g_prog[i]); g_prog[i] = 0; }
        if (g_linear) { p_glDeleteSamplers(1, &g_linear); g_linear = 0; }
        if (g_fbo) { p_glDeleteFramebuffers(1, &g_fbo); g_fbo = 0; }
        if (p_glDeleteQueries) for (auto& t : g_t) if (t.q[0]) { p_glDeleteQueries(N_MARK, t.q); memset(&t, 0, sizeof(t)); }
    }
    g_half = g_edges = false; g_base = 0;
    SWSE_Msg(msg, len, "SMAA off");
    return 1;
}
static void SWSE_CALL OnReload(uint32_t, const void*, void*) { bool was = g_ultra; Load(); bool now = g_ultra; g_ultra = was; Quality(now); }

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion     = SWSE_PLUGIN_API_VERSION;
    info->name           = "smaa";
    info->version        = SWSE_MAKE_VERSION(1, 2, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0);
    info->description    = "SMAA anti-aliasing, before the HUD is drawn";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_log  = SWSE_GET(swse, SWSELogAPI,     SWSE_IFACE_LOG,     1);
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_mem  = SWSE_GET(swse, SWSEMemoryAPI,  SWSE_IFACE_MEMORY,  1);
    g_mods = SWSE_GET(swse, SWSEModsAPI,    SWSE_IFACE_MODS,    1);
    g_gl   = SWSE_GET(swse, SWSEGLAPI,      SWSE_IFACE_GL,      1);
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,    SWSE_IFACE_FRAME,    1);
    const SWSEEventsAPI*   ev    = SWSE_GET(swse, SWSEEventsAPI,   SWSE_IFACE_EVENTS,   1);
    const SWSEFeaturesAPI* feat  = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_log || !g_con || !g_mem || !g_mods || !g_gl || !frame || !ev || !feat) return 0;
    SWSECommandDesc c; memset(&c, 0, sizeof(c));
    c.size = sizeof(c); c.name = "smaa"; c.fn = Cmd;
    c.help = "smaa [half | edges | high | ultra] - anti-aliasing";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, NULL) != SWSE_OK) return 0;
    if (g_gl->AddBindTextureListener(g_self, OnBind, NULL) != SWSE_OK) return 0;
    ev->Subscribe(g_self, SWSE_EV_MODS_RELOADED, OnReload, NULL);
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}
