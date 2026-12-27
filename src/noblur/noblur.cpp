// noblur.cpp - turns off distance blur and glow trails in Stranger's Wrath HD (SWSE plugin).
//
// Distance blur is depth of field: things further from the focus point than a
// "range" fade to a blurred copy of the picture. There is no off switch, so this
// makes the range so large that everything is inside it.
//
// Glow trails: lamps and other bright things leave fading copies behind when the
// camera turns. The glow picture of a frame starts with a fifth of the finished
// glow of the frame before, and the passes after that brighten it: 46% of it comes
// back, frame after frame. So the old glow is wiped once a frame is shown. Its
// share of the brightness goes missing with it; the weight of the blur passes,
// which nothing else reads, makes up for that. Only data is changed, never code.
//
// SWSE's own graphics add-on softens the distance as well (dof_enable, on
// unless graphics.txt says otherwise). That is switched off through SWSE.

#include "swse_plugin_api.h"
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t STEAM_STAMP = 0x508AA980;

// Offsets in stranger.exe (Steam build)
static const uint32_t PP_HANDLE  = 0x650704;   // handle to PlayerPrefs: slot, serial (words)
static const uint32_t OBJ_TABLE  = 0x5D55F0;              // object table: pointer, serial; 6 bytes each
static const uint32_t PP_VTABLE  = 0x36AC84;
static const uint32_t PP_RANGE   = 0x3A4;                 // PlayerPrefs::m_dofRange

static const uint32_t GLOW_OLD   = 0x63587C;              // -> last frame's glow {texture, surface}; the second
                                                          // one is for frames drawn for something else
static const uint32_t GLOW_GAIN  = 0x3FA6E4;              // weight of each of the four samples of a blur pass
static const float    GAIN_GAME  = 0.331f;                // four passes, 0.8 new + 0.2 old: 4.59 when standing still
static const float    GAIN_OURS  = 0.38688f;              // the same 4.59 without the old
static const uint32_t MAP_MASK   = 0x64CA30, MAP = 0x64CA3C;   // surface -> its OpenGL side (0x6B1C80)

static const float FAR_RANGE = 1000000.0f;                // in focus: everything
static const float SANE      = 20000.0f;                  // the game's own values are far below this

struct Slot { const char* name; uint32_t rva; float orig; bool have; };
static Slot g_slot[] = {
    { "area, start",  0x635F60, 0, false },   // blend between two areas' ranges
    { "area, end",    0x635F64, 0, false },
    { "scene",        0x63AF74, 0, false },   // the level's, area's or cutscene's range
    { "in use",       0x4012B0, 0, false },   // what the renderer reads
};

static SWSEPluginHandle      g_self;
static const SWSEConsoleAPI* g_con;
static const SWSEMemoryAPI*  g_mem;
static const SWSEModsAPI*    g_mods;
static uint32_t g_base;
static float    g_ppOrig;
static uint32_t g_ppObj;          // the PlayerPrefs object g_ppOrig belongs to
static bool     g_doSwse;         // look at SWSE's own blur on the next frame
static const SWSEGLAPI* g_gl;
static const char* g_glowWhy = "waiting for a level";
static uint32_t g_wiped;          // how often, lately

typedef void (APIENTRY* GenFb_t)(GLsizei, GLuint*); typedef void (APIENTRY* BindFb_t)(GLenum, GLuint);
typedef void (APIENTRY* FbTex_t)(GLenum, GLenum, GLenum, GLuint, GLint); typedef GLenum (APIENTRY* FbOk_t)(GLenum);
static GenFb_t p_gen, p_del; static BindFb_t p_bind; static FbTex_t p_tex; static FbOk_t p_ok;
static GLuint g_fbo;

static bool R(uint32_t a, uint32_t* v) { return g_mem->Read(a, v, 4) == SWSE_OK; }
static GLuint GlowTexture(uint32_t slot) {
    uint32_t t, key, mask, map, n, k, id;
    if (!R(g_base + slot, &t) || !t || !R(t + 4, &key) || !key || !R(g_base + MAP_MASK, &mask) || !R(g_base + MAP, &map) || !map) return 0;
    uint32_t x = key >> 6 ^ key; x = x >> 4 ^ key; x = x >> 4 ^ key; x = (x >> 3 ^ key) & mask;
    if (!R(map + x * 4, &n)) return 0;
    for (int i = 0; n && i < 200; i++) {
        if (!R(n, &k)) return 0;
        if (k == key) return R(n - 4 + 0x50, &id) && id && glIsTexture(id) ? id : 0;
        if (!R(n + 4, &n)) return 0;
    }
    return 0;
}
static void SetGain(bool ours) {
    float v;
    if (g_mem->Read(g_base + GLOW_GAIN, &v, 4) != SWSE_OK) return;
    if (ours && v > GAIN_GAME - 0.0001f && v < GAIN_GAME + 0.0001f) g_mem->Write(g_base + GLOW_GAIN, &GAIN_OURS, 4);
    if (!ours && v == GAIN_OURS) g_mem->Write(g_base + GLOW_GAIN, &GAIN_GAME, 4);
}
// The frame is on its way to the screen: nobody needs this glow any more but the next frame.
static void WipeGlow() {
    if (!g_gl || !wglGetCurrentContext()) return;
    GLuint t[2] = { GlowTexture(GLOW_OLD), GlowTexture(GLOW_OLD + 4) };
    if (!t[0] && !t[1]) { SetGain(false); return; }
    if (!p_ok) {
        p_gen = (GenFb_t)g_gl->GetProc("glGenFramebuffersEXT"); p_del = (GenFb_t)g_gl->GetProc("glDeleteFramebuffersEXT"); p_bind = (BindFb_t)g_gl->GetProc("glBindFramebufferEXT");
        p_tex = (FbTex_t)g_gl->GetProc("glFramebufferTexture2DEXT"); p_ok = (FbOk_t)g_gl->GetProc("glCheckFramebufferStatusEXT");
    }
    if (!p_gen || !p_del || !p_bind || !p_tex || !p_ok) { g_glowWhy = "this graphics driver cannot"; g_gl = NULL; return; }
    GLint draw = 0, read = 0; bool ok = false;
    glGetIntegerv(0x8CA6, &draw); glGetIntegerv(0x8CAA, &read);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    if (!g_fbo) p_gen(1, &g_fbo);
    p_bind(0x8D40, g_fbo);
    glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1); glClearColor(0, 0, 0, 0);
    for (int i = 0; i < 2; i++) {
        if (!t[i] || (i && t[1] == t[0])) continue;
        p_tex(0x8D40, 0x8CE0, GL_TEXTURE_2D, t[i], 0);
        if (p_ok(0x8D40) == 0x8CD5) { glClear(GL_COLOR_BUFFER_BIT); ok = true; }
    }
    p_tex(0x8D40, 0x8CE0, GL_TEXTURE_2D, 0, 0);
    p_bind(0x8CA9, draw); p_bind(0x8CA8, read);
    glPopAttrib();
    while (glGetError() != GL_NO_ERROR) {}
    SetGain(ok);
    if (ok) g_wiped++;
    g_glowWhy = ok ? "off" : "the glow picture cannot be written to";
}

static bool Sane(float v) { return v >= 0 && v <= SANE; }      // false for NaN too

static uint32_t PlayerPrefs() {
    uint16_t h[2], serial; uint32_t obj, vt;
    if (g_mem->Read(g_base + PP_HANDLE, h, 4) != SWSE_OK) return 0;
    uint32_t e = g_base + OBJ_TABLE + 6u * h[0];
    if (g_mem->Read(e, &obj, 4) != SWSE_OK || g_mem->Read(e + 4, &serial, 2) != SWSE_OK) return 0;
    if (!obj || serial != h[1]) return 0;
    if (g_mem->Read(obj, &vt, 4) != SWSE_OK || vt != g_base + PP_VTABLE) return 0;
    return obj;
}

static void Hold(uint32_t addr, float* orig, bool* have) {
    float v;
    if (g_mem->Read(addr, &v, 4) != SWSE_OK || v == FAR_RANGE) return;
    if (Sane(v)) { *orig = v; *have = true; }
    if (*have) g_mem->Write(addr, &FAR_RANGE, 4);              // never over something we cannot put back
}

static void PutBack(uint32_t addr, float orig, bool have) {
    float v;
    if (have && g_mem->Read(addr, &v, 4) == SWSE_OK && !Sane(v)) g_mem->Write(addr, &orig, 4);
}

// SWSE's dof_enable as graphics.txt has it: -1 no graphics.txt, else its value.
static float SwseBlur() {
    char path[300]; static char buf[65536]; DWORD n = 0; float val = 1;      // absent means on
    if (!g_mods->FindModFile("graphics.txt", path, sizeof(path))) return -1;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (!ReadFile(h, buf, sizeof(buf) - 1, &n, 0)) n = 0;
    CloseHandle(h); buf[n] = 0;
    for (char* l = strtok(buf, "\r\n"); l; l = strtok(NULL, "\r\n")) {
        char key[64]; float v;
        if (sscanf(l, "%63s %f", key, &v) == 2 && !lstrcmpiA(key, "dof_enable")) val = v;
    }
    return val;
}

static void SWSE_CALL OnTick(const SWSEFrameInfo*, void*) {
    if (g_doSwse) {
        g_doSwse = false;
        if (SwseBlur() > 0) g_con->Execute(g_self, "set dof_enable 0");
    }
    for (Slot& s : g_slot) Hold(g_base + s.rva, &s.orig, &s.have);
    uint32_t pp = PlayerPrefs();
    bool have = pp && pp == g_ppObj;
    if (pp) Hold(pp + PP_RANGE, &g_ppOrig, &have);
    g_ppObj = have ? pp : 0;
    WipeGlow();
}

static void SWSE_CALL Cmd(int32_t, const char* const*, void*) {
    float use = 0, player = 0; uint32_t pp = PlayerPrefs();
    g_mem->Read(g_base + 0x4012B0, &use, 4);
    SWSE_Printf(g_con, g_self, "noblur: the game's distance blur is %s", use >= SANE ? "off" : "on");
    if (pp && g_mem->Read(pp + PP_RANGE, &player, 4) == SWSE_OK)
        SWSE_Printf(g_con, g_self, "  during play: range %g (the game's own: %g)", player, pp == g_ppObj ? g_ppOrig : player);
    else SWSE_Printf(g_con, g_self, "  during play: no level loaded yet");
    SWSE_Printf(g_con, g_self, "  glow trails: %s", g_glowWhy);
    float s = SwseBlur();
    SWSE_Printf(g_con, g_self, "  SWSE's distance softening: %s", s < 0 ? "not installed" : s > 0 ? "on" : "off");
}

static void SWSE_CALL OnReload(uint32_t, const void*, void*) { g_doSwse = true; }

static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    SWSEGameInfo gi; memset(&gi, 0, sizeof(gi)); gi.size = sizeof(gi);
    if (g_mem->GameInfo(&gi) != SWSE_OK || gi.timeDateStamp != STEAM_STAMP) {
        SWSE_Msg(msg, len, "noblur: this is not the Steam build it knows - left off"); return 0;
    }
    g_base = gi.imageBase; g_ppObj = 0; g_doSwse = true;
    for (Slot& s : g_slot) s.have = false;
    SWSE_Msg(msg, len, "distance blur and glow trails off - `noblur` shows the state");
    return 1;
}

static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) {
    for (Slot& s : g_slot) PutBack(g_base + s.rva, s.orig, s.have);
    uint32_t pp = PlayerPrefs();
    if (pp && pp == g_ppObj) PutBack(pp + PP_RANGE, g_ppOrig, true);
    SetGain(false);
    if (g_fbo && p_del && wglGetCurrentContext()) { p_del(1, &g_fbo); g_fbo = 0; }
    if (SwseBlur() == 0) g_con->Execute(g_self, "set dof_enable 1");
    SWSE_Msg(msg, len, "distance blur and glow trails are back to normal");
    return 1;
}

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion     = SWSE_PLUGIN_API_VERSION;
    info->name           = "noblur";
    info->version        = SWSE_MAKE_VERSION(1, 1, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0);
    info->description    = "turns off distance blur and glow trails";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_mem  = SWSE_GET(swse, SWSEMemoryAPI,  SWSE_IFACE_MEMORY,  1);
    g_mods = SWSE_GET(swse, SWSEModsAPI,    SWSE_IFACE_MODS,    1);
    g_gl   = SWSE_GET(swse, SWSEGLAPI,      SWSE_IFACE_GL,      1);        // optional: the glow trails
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,    SWSE_IFACE_FRAME,    1);
    const SWSEEventsAPI*   ev    = SWSE_GET(swse, SWSEEventsAPI,   SWSE_IFACE_EVENTS,   1);
    const SWSEFeaturesAPI* feat  = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_con || !g_mem || !g_mods || !frame || !ev || !feat) return 0;
    SWSECommandDesc c; memset(&c, 0, sizeof(c));
    c.size = sizeof(c); c.name = "noblur"; c.fn = Cmd;
    c.help = "noblur - is the distance blur off?";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    ev->Subscribe(g_self, SWSE_EV_MODS_RELOADED, OnReload, 0);
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, 0) != SWSE_OK) return 0;
    return feat->SetHandlers(g_self, OnEnable, OnDisable, 0) == SWSE_OK;
}
