// foliagefix.cpp - lets grass sway as it should, and nothing else (SWSE plugin).
//
// SWSE's `foliage` feature makes plants sway by adding lines to the game's vertex
// programs, the small texts that place every point. SWSE 1.1.1 puts them behind the
// first line that reads the vertex position. That goes wrong in three ways:
//
//  - In many programs that line computes one number, for a texture or the fog. The
//    added lines then read parts of a register that nothing has written. Where the
//    leftover there is infinite the point is lost for a frame, with every triangle
//    around it: the holes in walls and characters.
//  - On NVIDIA cards the game's compiler writes "MUL.F" and "DP4.F" where SWSE looks
//    for "MUL" and "DP4 ". The sway then goes in before the model's offset is added,
//    so a plant bends about the middle of its box and not about its root, and the
//    push by the player is never added at all.
//  - Programs that have no model at all (particles, beams, sky, screen) get it too.
//
// This looks at each text SWSE hands to the driver, takes SWSE's lines out again
// (all of them hold the word "swse", none of the game's do) and puts them where they
// belong: swayinject.h says where that is. A program that has no such place goes in
// as the game made it.
//
// It gets to see the texts by changing one pointer in SWSE's data: where it keeps
// the address of glProgramStringARB. No code and no file is changed.
#include "swse_plugin_api.h"
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rework.h"

#define VP 0x8620                        // GL_VERTEX_PROGRAM_ARB
#define FMT_ASCII 0x8875
#define P_LENGTH 0x8627
#define P_STRING 0x8628
#define P_BINDING 0x8677
#define MAX_ID 4096

static SWSEPluginHandle      g_self;
static const SWSEConsoleAPI* g_con;
static const SWSELogAPI*     g_log;
static HMODULE g_swse;

typedef void (APIENTRY *String_t)(GLenum, GLenum, GLsizei, const void*);
typedef void (APIENTRY *Bind_t)(GLenum, GLuint);
typedef void (APIENTRY *Getiv_t)(GLenum, GLenum, GLint*);
typedef void (APIENTRY *GetStr_t)(GLenum, GLenum, void*);
typedef GLboolean (APIENTRY *IsProg_t)(GLuint);
static String_t g_string; static Bind_t g_bind; static Getiv_t g_getiv; static GetStr_t g_getstr; static IsProg_t g_isprog;

static bool     g_on;
static uint32_t* g_slot[8]; static int g_slots;    // where SWSE keeps the pointer
static uint32_t g_tick;
static uint8_t  g_seen[MAX_ID];                    // per program: 0 not seen, 1 sways, 2 as the game made it
static int      g_why[SWAY_REASONS];               // why programs were left alone

static void APIENTRY MyString(GLenum target, GLenum format, GLsizei len, const void* text) {
    if (g_on && target == VP && text && len > 0) {
        char* out; int n, why = 0;
        int kind = Rework((const char*)text, len, &out, &n, &why);
        if (kind) {
            GLint id = 0; g_getiv(VP, P_BINDING, &id);
            if (id > 0 && id < MAX_ID) { if (kind == 2 && g_seen[id] != 2) g_why[why]++; g_seen[id] = (uint8_t)kind; }
            g_string(target, format, n, out);      // a driver's complaint is left for SWSE to find: it puts the game's own back
            free(out);
            return;
        }
    }
    g_string(target, format, len, text);
}
// Programs SWSE changed before we could look on.
static void Sweep() {
    GLint was = 0; g_getiv(VP, P_BINDING, &was);
    int redone = 0;
    for (GLuint id = 1; id < MAX_ID; id++) {
        if (g_seen[id] || !g_isprog(id)) continue;
        GLint len = 0; g_bind(VP, id); g_getiv(VP, P_LENGTH, &len);
        if (len <= 0 || len > 256 * 1024) continue;
        char* t = (char*)calloc(1, len + 1); if (!t) break;
        g_getstr(VP, P_STRING, t); len = (GLint)strlen(t);
        if (Has(t, t + len, "swsew")) { MyString(VP, FMT_ASCII, len, t); redone++; }
        free(t);
    }
    g_bind(VP, was);
    while (glGetError() != GL_NO_ERROR) {}         // a fragment program's number makes Bind complain
    if (redone && g_log) SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "%d program(s) SWSE had changed already were done again", redone);
}
// Finds SWSE's pointer(s) to `from` and turns them to `to`. Only its writable data is looked at.
static bool Swap(const void* from, const void* to) {
    bool any = false;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((char*)g_swse + ((IMAGE_DOS_HEADER*)g_swse)->e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (!(s->Characteristics & IMAGE_SCN_MEM_WRITE) || (s->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint32_t* p = (uint32_t*)((char*)g_swse + s->VirtualAddress); uint32_t* e = p + s->Misc.VirtualSize / 4;
        for (; p < e && g_slots < 8; p++) if (*p == (uint32_t)from) { *p = (uint32_t)to; g_slot[g_slots++] = p; any = true; }
    }
    return any;
}
static bool Find() {
    if (g_string) return true;
    g_bind   = (Bind_t)(void*)wglGetProcAddress("glBindProgramARB");
    g_getiv  = (Getiv_t)(void*)wglGetProcAddress("glGetProgramivARB");
    g_getstr = (GetStr_t)(void*)wglGetProcAddress("glGetProgramStringARB");
    g_isprog = (IsProg_t)(void*)wglGetProcAddress("glIsProgramARB");
    String_t s = (String_t)(void*)wglGetProcAddress("glProgramStringARB");
    if (g_bind && g_getiv && g_getstr && g_isprog) g_string = s;
    return g_string != NULL;
}
// SWSE looks the address up when foliage first runs, so keep looking until it has.
static void SWSE_CALL OnTick(const SWSEFrameInfo*, void*) {
    if (!g_on || g_slots || (g_tick++ & 7) || !Find()) return;
    if (Swap((void*)g_string, (void*)MyString)) { if (g_log) SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "watching what foliage changes"); Sweep(); }
}
static void SWSE_CALL Cmd(int32_t, const char* const*, void*) {
    int sway = 0, back = 0;
    for (int i = 0; i < MAX_ID; i++) { sway += g_seen[i] == 1; back += g_seen[i] == 2; }
    if (!g_on) { SWSE_Printf(g_con, g_self, "foliagefix: off - `features foliagefix on`"); return; }
    if (!g_slots) { SWSE_Printf(g_con, g_self, "foliagefix: ready, foliage has not run yet - `features foliage on`"); return; }
    SWSE_Printf(g_con, g_self, "foliagefix: %d program(s) sway, %d left as the game made them", sway, back);
    for (int i = 1; i < SWAY_REASONS; i++) if (g_why[i]) SWSE_Printf(g_con, g_self, "  %d: %s", g_why[i], kSwayReason[i]);
}
static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    if (!g_swse) { SWSE_Msg(msg, len, "foliagefix: could not find SWSE in memory - left off"); return 0; }
    g_on = true; g_tick = 0; memset(g_seen, 0, sizeof(g_seen)); memset(g_why, 0, sizeof(g_why));
    SWSE_Msg(msg, len, "plants sway about their roots and nothing else moves - `foliagefix` shows the state");
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) {
    g_on = false;
    for (int i = 0; i < g_slots; i++) if (*g_slot[i] == (uint32_t)MyString) *g_slot[i] = (uint32_t)g_string;
    g_slots = 0;
    SWSE_Msg(msg, len, "foliagefix off - programs already changed stay so until foliage is switched off and on");
    return 1;
}

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion = SWSE_PLUGIN_API_VERSION; info->name = "foliagefix"; info->version = SWSE_MAKE_VERSION(2, 0, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0); info->description = "plants sway about their roots, and nothing else moves";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_log  = SWSE_GET(swse, SWSELogAPI,     SWSE_IFACE_LOG,     1);
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,    SWSE_IFACE_FRAME,    1);
    const SWSEFeaturesAPI* feat  = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_con || !frame || !feat) return 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(void*)g_con->Print, &g_swse);
    SWSECommandDesc c; memset(&c, 0, sizeof(c)); c.size = sizeof(c); c.name = "foliagefix"; c.fn = Cmd; c.help = "foliagefix - what it did to the swaying programs";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, NULL) != SWSE_OK) return 0;
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}
