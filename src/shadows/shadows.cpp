// shadows.cpp - steadier shadows in Stranger's Wrath HD (SWSE plugin).
//
// Shadows flicker in patches of fine stripes on hats, cloth and walls: surfaces
// that shade themselves by mistake. The game guards against that by drawing the
// shadow picture a little further away (glPolygonOffset), by a fixed distance
// only - the part that grows with the slant of a surface is 0. As it fits the
// shadow picture to the camera anew every frame, the mistake comes and goes.
// This sets the slant part. Two numbers in the game's data, never code; only its
// shadow pass (0x5D32C0) reads them.
//
// Sharper shadows (1.3). The game draws its two shadow pictures, one for the world
// and one for the character, 512 x 512 whatever the screen is (0x5D27B0), fits them
// to the view anew every frame without snapping (0x5D3E70, 0x5D3A50) and reads them
// with one sample. On a 4K screen one shadow texel covers many pixels, and as the fit
// moves, shadow edges crawl and blink. `shadows res 2048` gives those pictures more
// texels. The size is written into the game's code, which this does not touch. It
// works one level down instead: the game draws into textures on one framebuffer
// object, attaching them through a pointer in its data (glFramebufferTexture2DEXT,
// 0x7E82E8). This watches that pointer and glBindFramebufferEXT (0x7E82D4), knows the
// shadow pass by its polygon offset (the 494 above, 162 and 650), gives the textures
// it is about to draw into a larger size, and from then on scales the viewport and scissor the
// game asks for whenever one of them is drawn into. Shadows are looked up with
// coordinates from 0 to 1, so nothing else has to know.
//
// "Layers" (1.2) is still there but off unless asked for: the game lets relief, shine
// and shadow layers through only where their depth is EQUAL to the picture below.
// `shadows layers on` makes that "equal or nearer". Every vertex program the game can
// build computes depth with the same operations for the same kind of mesh (dag.py),
// so the equal test should not miss, and in play the setting cured nothing.
#include "swse_plugin_api.h"
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GAME_STAMP  0x508AA980u
#define RVA_SLOPE   0x5D53D4u            // float, the game's own: 0
#define RVA_OFFSET  0x3FF210u            // float, the game's own: 494
#define RVA_DEPTHFUNC  0x3502A4u         // import table: glDepthFunc
#define RVA_DEPTHRANGE 0x350268u         // import table: glDepthRange
#define RVA_ENABLE     0x35025Cu         // import table: glEnable, glDisable, glViewport, glScissor, glPolygonOffset
#define RVA_DISABLE    0x350288u
#define RVA_VIEWPORT   0x350264u
#define RVA_SCISSOR    0x350294u
#define RVA_POLYOFFSET 0x35028Cu
#define RVA_DRAWELEMS  0x350204u         // import table: glDrawElements, glDrawArrays
#define RVA_DRAWARRAYS 0x350258u
#define RVA_BINDFBO    0x3E82D4u         // the game's pointer to glBindFramebufferEXT
#define RVA_FBOTEX     0x3E82E8u         // and to glFramebufferTexture2DEXT
#define RVA_OFFSET_OLD 0x3FF214u         // float 162: the shadow pass's other technique
#define RVA_OFFSET_CHR 0x3FF240u         // float 650: the character's shadow picture
#define RVA_VIEW_NOW   0x63BE08u         // the view the game is drawing now (set in 0x601BA0)
#define RVA_WATER_A    0x639F08u         // the water's two pictures of the world, made 512 x 512 in 0x5991A0:
#define RVA_WATER_B    0x639F0Cu         // what the surface mirrors, and what shows through it
#define GAME_RES 512
static const float kSlope0 = 0, kOffset0 = 494;

static SWSEPluginHandle      g_self;
static const SWSEConsoleAPI* g_con;
static const SWSEMemoryAPI*  g_mem;
static const SWSEModsAPI*    g_mods;
static const SWSELogAPI*     g_log;
static uint32_t g_base;
static float    g_slope, g_offset;
static float    g_pull;                  // how far layers are pulled, in steps of a 24-bit depth buffer; 0 = as the game does
static int      g_res = GAME_RES;        // side of the shadow pictures; 512 = as the game does
static int      g_water = GAME_RES;      // side of the water's pictures; 512 = as the game does

typedef void (APIENTRY *DepthFunc_t)(GLenum);
typedef void (APIENTRY *DepthRange_t)(GLclampd, GLclampd);
static DepthFunc_t  g_func;              // what the table pointed to
static DepthRange_t g_range;
static double   g_near = 0, g_far = 1;   // the range the game wants
static bool     g_layer;                 // layers are being drawn
static uint32_t g_count, g_last;         // times that happened: now, in the last frame


// ---- sharper shadow pictures -------------------------------------------------------
typedef void (APIENTRY *Cap_t)(GLenum);
typedef void (APIENTRY *Rect_t)(GLint, GLint, GLsizei, GLsizei);
typedef void (APIENTRY *PolyOff_t)(GLfloat, GLfloat);
typedef void (APIENTRY *BindFbo_t)(GLenum, GLuint);
typedef void (APIENTRY *FboTex_t)(GLenum, GLenum, GLenum, GLuint, GLint);
static Cap_t g_enable, g_disable; static Rect_t g_viewport, g_scissor; static PolyOff_t g_polyoff;
static BindFbo_t g_bindfbo; static FboTex_t g_fbotex;
typedef void (APIENTRY *DrawE_t)(GLenum, GLsizei, GLenum, const void*);
typedef void (APIENTRY *DrawA_t)(GLenum, GLint, GLsizei);
static DrawE_t g_drawe; static DrawA_t g_drawa;
static bool   g_dirty;                                // attachments or pass changed since Grow last looked
static bool   g_resHooked;
static GLuint g_fbo, g_att[3];                       // bound framebuffer; its colour, depth and stencil textures
static bool   g_offOn; static float g_units;          // polygon offset: on, and its units
static int    g_vp[4], g_sc[4]; static bool g_haveVp, g_haveSc;   // what the game last asked for
static int    g_scale = 1;                            // what is applied to them now
#define MAX_BIG 16
static struct { GLuint tex; int side; } g_big[MAX_BIG]; static int g_bigN;
static uint32_t g_resized, g_refused;                 // for `shadows`

static int Side(GLuint tex) { for (int i = 0; i < g_bigN; i++) if (g_big[i].tex == tex) return g_big[i].side; return 0; }
static void Apply() {
    GLuint t = g_att[0] ? g_att[0] : g_att[1];
    int side = g_fbo && t ? Side(t) : 0, s = side ? side / GAME_RES : 1;
    if (s == g_scale) return;
    g_scale = s;
    if (!g_viewport || !g_scissor) return;
    if (g_haveVp) g_viewport(g_vp[0] * s, g_vp[1] * s, g_vp[2] * s, g_vp[3] * s);
    if (g_haveSc) g_scissor(g_sc[0] * s, g_sc[1] * s, g_sc[2] * s, g_sc[3] * s);
}
static void Size(GLuint tex, int* w, int* h, GLint* fmt) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, w); glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, h);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, fmt);
}
// Is the game drawing one of the water's pictures? It says so itself, in its data.
static bool WaterNow() {
    if (g_water <= GAME_RES) return false;
    uint32_t now = *(uint32_t*)(g_base + RVA_VIEW_NOW);
    return now && (now == *(uint32_t*)(g_base + RVA_WATER_A) || now == *(uint32_t*)(g_base + RVA_WATER_B));
}
// The shadow pass, or the water's, is drawing into the textures attached now: give them more texels.
static void Grow(int want, const char* what) {
    g_dirty = false;
    if (want <= GAME_RES || !g_fbo) return;
    GLuint t[3] = { g_att[0], g_att[1], g_att[2] == g_att[1] ? 0 : g_att[2] };
    bool any = false;
    for (int i = 0; i < 3; i++) if (t[i] && !Side(t[i])) any = true;
    if (!any) return;
    GLint was = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
    int w[3] = { 0, 0, 0 }, h[3] = { 0, 0, 0 }, side = want; GLint fmt[3] = { 0, 0, 0 }; bool own = false;
    for (int i = 0; i < 3; i++) {
        if (!t[i]) continue;
        if (int s = Side(t[i])) { w[i] = h[i] = s; continue; }
        Size(t[i], &w[i], &h[i], &fmt[i]);
        if (w[i] == GAME_RES && h[i] == GAME_RES) own = true;
    }
    // A texture of another size shares this framebuffer (the screen's depth, say): stay inside it.
    for (int i = 0; i < 3; i++) if (t[i] && !(w[i] == GAME_RES && h[i] == GAME_RES)) while (side > GAME_RES && (side > w[i] || side > h[i])) side /= 2;
    if (own && side > GAME_RES) {
        while (glGetError() != GL_NO_ERROR) {}
        for (int i = 0; i < 3 && g_bigN < MAX_BIG; i++) {
            if (!t[i] || w[i] != GAME_RES || h[i] != GAME_RES || Side(t[i])) continue;
            GLenum f = GL_RGBA, ty = GL_UNSIGNED_BYTE;
            if (fmt[i] == 0x1902 || (fmt[i] >= 0x81A5 && fmt[i] <= 0x81A7)) { f = 0x1902; ty = GL_UNSIGNED_INT; }          // depth
            else if (fmt[i] == 0x84F9 || fmt[i] == 0x88F0) { f = 0x84F9; ty = 0x84FA; }                                     // depth and stencil
            glBindTexture(GL_TEXTURE_2D, t[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, fmt[i], side, side, 0, f, ty, NULL);
            if (glGetError() != GL_NO_ERROR) {                                                                              // not taken: as it was
                glTexImage2D(GL_TEXTURE_2D, 0, fmt[i], GAME_RES, GAME_RES, 0, f, ty, NULL); while (glGetError() != GL_NO_ERROR) {}
                g_refused++; side = 0; break;
            }
            g_big[g_bigN].tex = t[i]; g_big[g_bigN++].side = side; g_resized++;
        }
        // A texture grown before the refusal goes back too: all of one framebuffer or none.
        if (!side) for (int i = 0; i < 3; i++) for (int k = 0; k < g_bigN; k++) if (t[i] && g_big[k].tex == t[i] && w[i] == GAME_RES) {
            GLenum f = GL_RGBA, ty = GL_UNSIGNED_BYTE;
            if (fmt[i] == 0x1902 || (fmt[i] >= 0x81A5 && fmt[i] <= 0x81A7)) { f = 0x1902; ty = GL_UNSIGNED_INT; } else if (fmt[i] == 0x84F9 || fmt[i] == 0x88F0) { f = 0x84F9; ty = 0x84FA; }
            glBindTexture(GL_TEXTURE_2D, t[i]); glTexImage2D(GL_TEXTURE_2D, 0, fmt[i], GAME_RES, GAME_RES, 0, f, ty, NULL);
            g_big[k] = g_big[--g_bigN]; g_resized--; break;
        }
        if (g_log) {
            if (side) SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "%s picture now %d x %d (textures %u %u %u were %dx%d %dx%d %dx%d)", what, side, side, t[0], t[1], t[2], w[0], h[0], w[1], h[1], w[2], h[2]);
            else      SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "the driver refused a larger %s picture - left as the game makes it", what);
        }
    } else if (own && g_log) { static bool told; if (!told) { told = true; SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "a shadow picture shares its framebuffer with a %dx%d texture - it stays 512", w[1] ? w[1] : w[0], h[1] ? h[1] : h[0]); } }
    glBindTexture(GL_TEXTURE_2D, was);
    int before = g_scale;
    Apply();
    if (g_scale != before) {                                               // new texels hold nothing yet: clear as the game just did
        GLboolean sc = glIsEnabled(GL_SCISSOR_TEST);
        if (sc) g_disable(GL_SCISSOR_TEST);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (sc) g_enable(GL_SCISSOR_TEST);
    }
}
static bool ShadowUnits(float u) {
    float a = 0, b = 0, c = 0;
    g_mem->Read(g_base + RVA_OFFSET, &a, 4); g_mem->Read(g_base + RVA_OFFSET_OLD, &b, 4); g_mem->Read(g_base + RVA_OFFSET_CHR, &c, 4);
    return u != 0 && (u == a || u == b || u == c);
}
static bool g_pass;                                                       // the shadow pass's polygon offset is in force
static void Pass() { g_pass = g_offOn && ShadowUnits(g_units); if (g_pass) g_dirty = true; }
// Before the pass draws, everything it set is in force: its offset and the textures it draws into.
// The water's pictures share their depth texture with the world's shadow picture (seen in play: with
// only the shadows enlarged, the reflections went). So one size serves both, the larger one asked for,
// and whatever else is drawn with an enlarged texture beside a 512 one is brought to the same size.
static void Look() {
    int want = g_res > g_water ? g_res : g_water;
    if (g_pass) Grow(want, "shadow"); else if (WaterNow()) Grow(want, "water");
    else if (g_att[0] && g_att[1] && !Side(g_att[0]) && Side(g_att[1])) Grow(Side(g_att[1]), "a matching");
}
static void APIENTRY MyDrawE(GLenum m, GLsizei n, GLenum ty, const void* ix) { if (g_dirty) Look(); g_drawe(m, n, ty, ix); }
static void APIENTRY MyDrawA(GLenum m, GLint first, GLsizei n) { if (g_dirty) Look(); g_drawa(m, first, n); }
static void APIENTRY MyEnable(GLenum c)  { g_enable(c);  if (c == GL_POLYGON_OFFSET_FILL) { g_offOn = true;  Pass(); } }
static void APIENTRY MyDisable(GLenum c) { g_disable(c); if (c == GL_POLYGON_OFFSET_FILL) { g_offOn = false; g_pass = false; } }
static void APIENTRY MyPolyOff(GLfloat f, GLfloat u) { g_polyoff(f, u); g_units = u; Pass(); }
static void APIENTRY MyViewport(GLint x, GLint y, GLsizei w, GLsizei h) { g_vp[0] = x; g_vp[1] = y; g_vp[2] = w; g_vp[3] = h; g_haveVp = true; g_viewport(x * g_scale, y * g_scale, w * g_scale, h * g_scale); }
static void APIENTRY MyScissor(GLint x, GLint y, GLsizei w, GLsizei h)  { g_sc[0] = x; g_sc[1] = y; g_sc[2] = w; g_sc[3] = h; g_haveSc = true; g_scissor(x * g_scale, y * g_scale, w * g_scale, h * g_scale); }
static void APIENTRY MyBindFbo(GLenum target, GLuint fbo) {
    g_bindfbo(target, fbo);
    if (fbo != g_fbo) { g_att[0] = g_att[1] = g_att[2] = 0; g_fbo = fbo; }      // the game has one; another's textures are not known here
    Apply();
}
static void APIENTRY MyFboTex(GLenum target, GLenum attachment, GLenum textarget, GLuint tex, GLint level) {
    g_fbotex(target, attachment, textarget, tex, level);
    int i = attachment == 0x8CE0 ? 0 : attachment == 0x8D00 ? 1 : attachment == 0x8D20 ? 2 : -1;
    if (i < 0) return;
    g_att[i] = tex; g_dirty = true;
    Apply();
}
static bool SwapPtr(uint32_t rva, void** real, void* mine) {
    void* now = NULL;
    if (g_mem->Read(g_base + rva, &now, 4) != SWSE_OK || !now || now == mine) return false;
    *real = now;
    return g_mem->Write(g_base + rva, &mine, 4) == SWSE_OK;
}
static void BackPtr(uint32_t rva, void* real, void* mine) {
    void* now = NULL;
    if (real && g_mem->Read(g_base + rva, &now, 4) == SWSE_OK && now == mine) g_mem->Write(g_base + rva, &real, 4);
}
// The game fills in its two framebuffer pointers when it starts its renderer: wait for them.
static bool ResHook() {
    if (g_resHooked) return true;
    void* a = NULL; void* b = NULL;
    if (g_mem->Read(g_base + RVA_BINDFBO, &a, 4) != SWSE_OK || g_mem->Read(g_base + RVA_FBOTEX, &b, 4) != SWSE_OK || !a || !b) return false;
    g_fbo = 0; g_att[0] = g_att[1] = g_att[2] = 0; g_scale = 1; g_haveVp = g_haveSc = false; g_pass = false;
    g_offOn = glIsEnabled(GL_POLYGON_OFFSET_FILL) != 0; glGetFloatv(GL_POLYGON_OFFSET_UNITS, &g_units);
    bool ok = SwapPtr(RVA_BINDFBO, (void**)&g_bindfbo, (void*)MyBindFbo) && SwapPtr(RVA_FBOTEX, (void**)&g_fbotex, (void*)MyFboTex)
           && SwapPtr(RVA_VIEWPORT, (void**)&g_viewport, (void*)MyViewport) && SwapPtr(RVA_SCISSOR, (void**)&g_scissor, (void*)MyScissor)
           && SwapPtr(RVA_POLYOFFSET, (void**)&g_polyoff, (void*)MyPolyOff) && SwapPtr(RVA_ENABLE, (void**)&g_enable, (void*)MyEnable)
           && SwapPtr(RVA_DISABLE, (void**)&g_disable, (void*)MyDisable)
           && SwapPtr(RVA_DRAWELEMS, (void**)&g_drawe, (void*)MyDrawE) && SwapPtr(RVA_DRAWARRAYS, (void**)&g_drawa, (void*)MyDrawA);
    g_resHooked = true;                                                    // also when only part went in: ResUnhook puts back what did
    return ok;
}
// Back to 512: the textures as the game made them, its pointers as they were. On the render thread.
static void ResUnhook() {
    if (!g_resHooked) return;
    if (g_bigN) {
        GLint was = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &was);
        for (int i = 0; i < g_bigN; i++) {
            int w, h; GLint fmt; Size(g_big[i].tex, &w, &h, &fmt);
            if (w != g_big[i].side) continue;                               // the game has made it anew since
            GLenum f = GL_RGBA, ty = GL_UNSIGNED_BYTE;
            if (fmt == 0x1902 || (fmt >= 0x81A5 && fmt <= 0x81A7)) { f = 0x1902; ty = GL_UNSIGNED_INT; } else if (fmt == 0x84F9 || fmt == 0x88F0) { f = 0x84F9; ty = 0x84FA; }
            glTexImage2D(GL_TEXTURE_2D, 0, fmt, GAME_RES, GAME_RES, 0, f, ty, NULL);
        }
        glBindTexture(GL_TEXTURE_2D, was); while (glGetError() != GL_NO_ERROR) {}
        g_bigN = 0;
    }
    Apply();                                                               // scale 1 again for what is bound now
    BackPtr(RVA_BINDFBO, (void*)g_bindfbo, (void*)MyBindFbo); BackPtr(RVA_FBOTEX, (void*)g_fbotex, (void*)MyFboTex);
    BackPtr(RVA_VIEWPORT, (void*)g_viewport, (void*)MyViewport); BackPtr(RVA_SCISSOR, (void*)g_scissor, (void*)MyScissor);
    BackPtr(RVA_POLYOFFSET, (void*)g_polyoff, (void*)MyPolyOff); BackPtr(RVA_ENABLE, (void*)g_enable, (void*)MyEnable); BackPtr(RVA_DISABLE, (void*)g_disable, (void*)MyDisable);
    BackPtr(RVA_DRAWELEMS, (void*)g_drawe, (void*)MyDrawE); BackPtr(RVA_DRAWARRAYS, (void*)g_drawa, (void*)MyDrawA);
    g_resHooked = false;
}
static int ResOk(float v) { int r = GAME_RES; while (r * 2 <= (int)v && r < 4096) r *= 2; return r; }

static float Clamp(float v, float lo, float hi) { return v >= lo ? (v <= hi ? v : hi) : lo; }
static bool Put(float slope, float offset) {
    return g_mem->Write(g_base + RVA_SLOPE, &slope, 4) == SWSE_OK && g_mem->Write(g_base + RVA_OFFSET, &offset, 4) == SWSE_OK;
}
static void SetRange(bool pulled) { g_range(g_near, pulled ? g_far - (g_far - g_near) * g_pull / 16777216.0 : g_far); }
static void APIENTRY MyDepthFunc(GLenum f) {
    bool layer = f == GL_EQUAL && g_pull > 0;
    if (layer != g_layer) { g_layer = layer; SetRange(layer); }
    if (layer) { g_count++; f = GL_LEQUAL; }
    g_func(f);
}
static void APIENTRY MyDepthRange(GLclampd n, GLclampd f) { g_near = n; g_far = f; SetRange(g_layer); }

static bool PutPtr(uint32_t rva, void* from, void* to) {
    void* now = NULL;
    if (g_mem->Read(g_base + rva, &now, 4) != SWSE_OK || now != from) return false;
    return g_mem->Write(g_base + rva, &to, 4) == SWSE_OK && g_mem->Read(g_base + rva, &now, 4) == SWSE_OK && now == to;
}
static bool g_depthHooked;
static bool Hook() {
    if (g_depthHooked) return true;
    g_mem->Read(g_base + RVA_DEPTHFUNC, &g_func, 4); g_mem->Read(g_base + RVA_DEPTHRANGE, &g_range, 4);
    if (!g_func || !g_range) return false;
    GLdouble r[2] = { 0, 1 }; glGetDoublev(GL_DEPTH_RANGE, r); g_near = r[0]; g_far = r[1];
    if (!PutPtr(RVA_DEPTHRANGE, (void*)g_range, (void*)MyDepthRange)) return false;
    if (PutPtr(RVA_DEPTHFUNC, (void*)g_func, (void*)MyDepthFunc)) return g_depthHooked = true;
    PutPtr(RVA_DEPTHRANGE, (void*)MyDepthRange, (void*)g_range); return false;
}
// If something else hooked on top of us since, ours stays in the chain and only passes calls on.
static void Unhook() {
    if (!g_depthHooked) return;
    g_depthHooked = false;
    if (g_layer) { g_layer = false; SetRange(false); g_func(GL_LEQUAL); }
    PutPtr(RVA_DEPTHFUNC, (void*)MyDepthFunc, (void*)g_func); PutPtr(RVA_DEPTHRANGE, (void*)MyDepthRange, (void*)g_range);
}
static bool g_on;
static void SWSE_CALL OnTick(const SWSEFrameInfo*, void*) {
    static bool told;
    if (g_on && (g_res > GAME_RES || g_water > GAME_RES) && !g_resHooked) { static uint32_t n; if (!(n++ & 15)) ResHook(); }
    g_last = g_count; g_count = 0;
    if (g_last && !told) { told = true; if (g_log) SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "layers are being held in place (%u times this frame, pull %g)", g_last, g_pull); }
}
static void Load() {
    char dir[260], path[300], line[200];
    g_slope = 3; g_offset = kOffset0; g_pull = 0; g_res = GAME_RES; g_water = GAME_RES;
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\shadows.txt", dir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char k[32]; float v;
        if (sscanf(line, " %31[a-z] = %f", k, &v) != 2) continue;
        if (!strcmp(k, "slope")) g_slope = Clamp(v, 0, 50); else if (!strcmp(k, "offset")) g_offset = Clamp(v, 0, 100000); else if (!strcmp(k, "layers")) g_pull = Clamp(v, 0, 4096); else if (!strcmp(k, "res")) g_res = ResOk(v); else if (!strcmp(k, "water")) g_water = ResOk(v);
    }
    fclose(f);
}
static void SWSE_CALL Cmd(int32_t argc, const char* const* argv, void*) {
    if (argc > 1 && !lstrcmpiA(argv[1], "layers")) {
        const char* a = argc > 2 ? argv[2] : ""; char* end; float v = (float)strtod(a, &end);
        if (!lstrcmpiA(a, "on")) v = 16; else if (!lstrcmpiA(a, "off")) v = 0;
        else if (end == a) { SWSE_Printf(g_con, g_self, "shadows layers on | off | <0 to 4096>"); return; }
        if (v > 0 && !Hook()) { SWSE_Printf(g_con, g_self, "shadows: could not reach the depth test - layers stay as the game draws them"); return; }
        g_pull = Clamp(v, 0, 4096); if (g_layer) SetRange(g_pull > 0);
        SWSE_Printf(g_con, g_self, g_pull > 0 ? "shadows: layers held in place (%g) for this session - shadows.txt keeps it" : "shadows: layers as the game draws them, for this session", g_pull);
        return;
    }
    if (argc > 1 && !lstrcmpiA(argv[1], "res")) {
        int r = argc > 2 ? atoi(argv[2]) : 0;
        if (r != 512 && r != 1024 && r != 2048 && r != 4096) { SWSE_Printf(g_con, g_self, "shadows res 512 | 1024 | 2048 | 4096   (512 is the game's own)"); return; }
        if (r != g_res) { ResUnhook(); g_res = r; }
        SWSE_Printf(g_con, g_self, r > GAME_RES ? "shadows: shadow pictures %d x %d for this session - shadows.txt keeps it" : "shadows: shadow pictures as the game makes them, 512 x 512, for this session", r, r);
        return;
    }
    if (argc > 1 && !lstrcmpiA(argv[1], "water")) {
        int r = argc > 2 ? atoi(argv[2]) : 0;
        if (r != 512 && r != 1024 && r != 2048 && r != 4096) { SWSE_Printf(g_con, g_self, "shadows water 512 | 1024 | 2048 | 4096   (512 is the game's own)"); return; }
        if (r != g_water) { ResUnhook(); g_water = r; }
        SWSE_Printf(g_con, g_self, r > GAME_RES ? "shadows: the water's pictures %d x %d for this session - shadows.txt keeps it" : "shadows: the water's pictures as the game makes them, 512 x 512, for this session", r, r);
        return;
    }
    if (argc > 1) {
        char* end; float v = (float)strtod(argv[1], &end);
        if (end == argv[1]) { SWSE_Printf(g_con, g_self, "shadows | shadows <slope, 0 to 50> | shadows <slope> <offset> | shadows res 512, 1024, 2048 or 4096 | shadows water 512 to 4096 | shadows layers on, off or a number"); return; }
        g_slope = Clamp(v, 0, 50);
        if (argc > 2) g_offset = Clamp((float)atof(argv[2]), 0, 100000);
        Put(g_slope, g_offset);
        SWSE_Printf(g_con, g_self, "shadows: slope %g, offset %g for this session - shadows.txt keeps it", g_slope, g_offset);
        return;
    }
    float s = -1, o = -1;
    g_mem->Read(g_base + RVA_SLOPE, &s, 4); g_mem->Read(g_base + RVA_OFFSET, &o, 4);
    SWSE_Printf(g_con, g_self, "shadows: slope %g, offset %g (the game's own: 0, 494)", s, o);
    if (g_pull > 0) SWSE_Printf(g_con, g_self, "  layers: held in place (%g), %u times in the last frame", g_pull, g_last); else SWSE_Printf(g_con, g_self, "  layers: as the game draws them");
    if (g_res <= GAME_RES) SWSE_Printf(g_con, g_self, "  shadow pictures: 512 x 512, as the game makes them - `shadows res 2048` for sharper ones");
    else if (!g_resHooked) SWSE_Printf(g_con, g_self, "  shadow pictures: %d asked for, waiting for the game's renderer", g_res);
    else if (!g_resized) SWSE_Printf(g_con, g_self, g_refused ? "  shadow pictures: %d asked for, but the driver refused - still 512" : "  shadow pictures: %d asked for, no shadow drawn yet", g_res);
    else { int lo = 8192, hi = 0; for (int i = 0; i < g_bigN; i++) { if (g_big[i].side < lo) lo = g_big[i].side; if (g_big[i].side > hi) hi = g_big[i].side; }
           if (lo == hi) SWSE_Printf(g_con, g_self, "  shadow pictures: %d x %d (%d textures; the game's own: 512)", hi, hi, g_bigN); else SWSE_Printf(g_con, g_self, "  shadow pictures: %d and %d (%d textures; the game's own: 512)", hi, lo, g_bigN); }
    SWSE_Printf(g_con, g_self, g_water > GAME_RES ? "  water's pictures: %d asked for (the game's own: 512)" : "  water's pictures: 512 x 512, as the game makes them - `shadows water 2048` for steadier reflections", g_water);
    SWSE_Printf(g_con, g_self, "  still flickering: a higher slope, `shadows 6`. Shadows coming loose from feet: a lower one, `shadows 1.5`");
}
static void SWSE_CALL OnReload(uint32_t, const void*, void*) {
    if (!g_on) return;
    int res = g_res, water = g_water; float pull = g_pull;
    Load(); Put(g_slope, g_offset);
    if (g_res != res || g_water != water) ResUnhook();
    if (g_pull > 0 && !Hook()) g_pull = 0; else if (pull > 0 && g_pull == 0 && g_layer) SetRange(false);
}
static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    SWSEGameInfo gi; memset(&gi, 0, sizeof(gi)); gi.size = sizeof(gi);
    if (g_mem->GameInfo(&gi) != SWSE_OK || gi.timeDateStamp != GAME_STAMP) { SWSE_Msg(msg, len, "shadows: this is not the Steam build it knows - left off"); return 0; }
    g_base = gi.imageBase;
    float s = -1, o = -1;
    if (g_mem->Read(g_base + RVA_SLOPE, &s, 4) != SWSE_OK || g_mem->Read(g_base + RVA_OFFSET, &o, 4) != SWSE_OK || s != kSlope0 || o != kOffset0) {
        SWSE_Msg(msg, len, "shadows: the game's values are not as expected (%g, %g) - left off", s, o); return 0;
    }
    Load();
    if (!Put(g_slope, g_offset)) { Put(kSlope0, kOffset0); SWSE_Msg(msg, len, "shadows: could not change the values - left off"); return 0; }
    if (g_pull > 0 && !Hook()) g_pull = 0;
    g_on = true; g_resized = g_refused = 0;
    SWSE_Msg(msg, len, "steadier shadows on, slope %g, shadow pictures %d - `shadows` shows the state", g_slope, g_res);
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) { g_on = false; Put(kSlope0, kOffset0); ResUnhook(); Unhook(); g_pull = 0; SWSE_Msg(msg, len, "shadows as the game draws them"); return 1; }

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion = SWSE_PLUGIN_API_VERSION; info->name = "shadows"; info->version = SWSE_MAKE_VERSION(1, 4, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0); info->description = "steadier and sharper shadows";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_mem  = SWSE_GET(swse, SWSEMemoryAPI,  SWSE_IFACE_MEMORY,  1);
    g_mods = SWSE_GET(swse, SWSEModsAPI,    SWSE_IFACE_MODS,    1);
    g_log  = SWSE_GET(swse, SWSELogAPI,     SWSE_IFACE_LOG,     1);
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,   SWSE_IFACE_FRAME,    1);
    const SWSEEventsAPI*   ev   = SWSE_GET(swse, SWSEEventsAPI,   SWSE_IFACE_EVENTS,   1);
    const SWSEFeaturesAPI* feat = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_con || !g_mem || !g_mods || !frame || !ev || !feat) return 0;
    SWSECommandDesc c; memset(&c, 0, sizeof(c)); c.size = sizeof(c); c.name = "shadows"; c.fn = Cmd; c.help = "shadows [<slope> [<offset>] | res <size> | water <size> | layers on/off] - steadier, sharper shadows and reflections";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, NULL) != SWSE_OK) return 0;
    ev->Subscribe(g_self, SWSE_EV_MODS_RELOADED, OnReload, NULL);
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}
