// modelfix.cpp - the Giant Sleg in one piece (SWSE plugin).
//
// The PC version sends the bones of a character to the graphics card with two
// numbers packed into one (0x605D20):
//     floor((x + 2) * 1024) + (y + 2) / 4
// That has room for y from -2 to 2. Beyond it y goes round and comes out 4 off, and
// the bone is turned the wrong way. The size of a character is part of these
// numbers, and the Giant Sleg is drawn 4 times as large as its model: half of its
// bones go wrong, others with every step, and it stretches and folds.
//
// What is lost can be worked out. The rows of a bone are equally long and stand
// square, and the other rows arrive whole. This adds that to the vertex program of
// every character, right where y is unpacked (fixtext.h). For characters of normal
// size nothing changes. At a size of exactly 4, y = 4 and y = -4 look the same, so
// the Giant Sleg is made 3.95 times as large instead.
//
// It gets to see the programs by changing one pointer in the memory of cgGL.dll:
// where that keeps the address of glProgramStringARB. No code and no file is changed.
#include "swse_plugin_api.h"
#include <windows.h>
#include <GL/gl.h>
#include "fixtext.h"

#define VP 0x8620                        // GL_VERTEX_PROGRAM_ARB
#define FMT_ASCII 0x8875
#define P_LENGTH 0x8627
#define P_STRING 0x8628
#define P_BINDING 0x8677
#define MAX_ID 4096
#define GAME_STAMP 0x508AA980u
#define SLEG_HASH  0x018AD12Du           // /data/prefs/Characters/GiantSlegPrefs.txt
#define OFF_SCALE  0x440                 // NPCPrefs: m_geoScaleMin, m_geoScaleMax
static const float kSize[2] = { 4, 4 }, kFits[2] = { 3.95f, 3.95f };

static SWSEPluginHandle      g_self;
static const SWSEConsoleAPI* g_con;
static const SWSELogAPI*     g_log;
static const SWSEMemoryAPI*  g_mem;
static const SWSEGameAPI*    g_game;
static HMODULE g_cg;

typedef void (APIENTRY *String_t)(GLenum, GLenum, GLsizei, const void*);
typedef void (APIENTRY *Bind_t)(GLenum, GLuint);
typedef void (APIENTRY *Getiv_t)(GLenum, GLenum, GLint*);
typedef void (APIENTRY *GetStr_t)(GLenum, GLenum, void*);
typedef GLboolean (APIENTRY *IsProg_t)(GLuint);
static String_t g_string; static Bind_t g_bind; static Getiv_t g_getiv; static GetStr_t g_getstr; static IsProg_t g_isprog;

static bool     g_on;
static uint32_t* g_slot;                            // where cgGL keeps the pointer
static uint32_t g_tick, g_sleg;                    // g_sleg: the record whose size was changed, 0 = none loaded
static uint8_t  g_done[MAX_ID];                    // programs repaired

static bool Has(const char* a, const char* end, const char* word) {
    size_t n = strlen(word);
    for (; a + n <= end; a++) if (!memcmp(a, word, n)) return true;
    return false;
}
static void APIENTRY MyString(GLenum target, GLenum format, GLsizei len, const void* text) {
    if (target == VP && g_on && text && len > 0) {
        int n; char* fixed = FixBones((const char*)text, len, &n);
        GLint id = 0; g_getiv(VP, P_BINDING, &id);
        if (id > 0 && id < MAX_ID) g_done[id] = fixed != NULL;
        if (fixed) {
            while (glGetError() != GL_NO_ERROR) {}
            g_string(target, format, n, fixed); free(fixed);
            if (glGetError() == GL_NO_ERROR) return;
            if (id > 0 && id < MAX_ID) g_done[id] = 0;               // the driver will not have it: the game's own then
            static bool told; if (!told && g_log) { told = true; SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "the driver refused a repaired program"); }
        }
    }
    g_string(target, format, len, text);
}
// Goes through the programs already made: repairs them, or puts them back (every added line says "bone").
static int Sweep(bool repair) {
    GLint was = 0; g_getiv(VP, P_BINDING, &was);
    int n = 0;
    for (GLuint id = 1; id < MAX_ID; id++) {
        if (!g_isprog(id) || (!repair && !g_done[id])) continue;
        GLint len = 0; g_bind(VP, id); g_getiv(VP, P_LENGTH, &len);
        if (len <= 0 || len > 256 * 1024) continue;
        char* t = (char*)calloc(1, len + 1); if (!t) break;
        g_getstr(VP, P_STRING, t); len = (GLint)strlen(t);
        if (repair) {
            int k; char* f = FixBones(t, len, &k);
            if (f) { free(f); MyString(VP, FMT_ASCII, len, t); n += g_done[id]; }
        } else {
            char* o = t; const char* stop = t + len;
            for (const char* l = t; l < stop; ) {
                const char* e = (const char*)memchr(l, '\n', stop - l); e = e ? e + 1 : stop;
                if (!Has(l, e, "bone")) { memmove(o, l, e - l); o += e - l; }
                l = e;
            }
            g_string(VP, FMT_ASCII, (GLsizei)(o - t), t); g_done[id] = 0; n++;
        }
        free(t);
    }
    g_bind(VP, was);
    while (glGetError() != GL_NO_ERROR) {}         // a fragment program's number makes Bind complain
    return n;
}
// cgGL's data points to its table of driver addresses: glProgramStringARB at 0x388, glBindProgramARB behind it.
static bool Swap() {
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((char*)g_cg + ((IMAGE_DOS_HEADER*)g_cg)->e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (!(s->Characteristics & IMAGE_SCN_MEM_WRITE) || (s->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint32_t* p = (uint32_t*)((char*)g_cg + s->VirtualAddress); uint32_t* e = p + s->Misc.VirtualSize / 4;
        for (; p < e; p++) {
            uint32_t two[2];
            if (*p < 0x10000 || (*p & 3) || *p > 0xFFFE0000u || g_mem->Read(*p + 0x388, two, 8) != SWSE_OK) continue;
            if (two[0] != (uint32_t)g_string || two[1] != (uint32_t)g_bind) continue;
            g_slot = (uint32_t*)(*p + 0x388); *g_slot = (uint32_t)MyString; return true;
        }
    }
    return false;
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
// The Giant Sleg's record comes and goes with the level that has one.
static void Size(bool fit) {
    if (fit) {
        uint32_t r = g_game->ResourceLookup(SLEG_HASH); float now[2];
        if (!r) { g_sleg = 0; return; }
        if (!g_game->IsA(r, "NPCPrefs") || g_mem->Read(r + OFF_SCALE, now, 8) != SWSE_OK || memcmp(now, kSize, 8)) return;
        if (g_mem->Write(r + OFF_SCALE, kFits, 8) == SWSE_OK) g_sleg = r;
    } else if (g_sleg) {
        float now[2];
        if (g_game->ResourceLookup(SLEG_HASH) == g_sleg && g_mem->Read(g_sleg + OFF_SCALE, now, 8) == SWSE_OK && !memcmp(now, kFits, 8)) g_mem->Write(g_sleg + OFF_SCALE, kSize, 8);
        g_sleg = 0;
    }
}
static void SWSE_CALL OnTick(const SWSEFrameInfo*, void*) {
    if (!g_on) return;
    if (!(g_tick & 7)) Size(true);
    if (!g_cg) g_cg = GetModuleHandleA("cgGL.dll");      // the game loads it when it first needs it
    if (g_cg && !g_slot && !(g_tick & 7) && Find() && Swap()) {
        int n = Sweep(true);
        if (g_log) SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "watching the character programs, %d repaired so far", n);
    }
    g_tick++;
}
static void SWSE_CALL Cmd(int32_t, const char* const*, void*) {
    int n = 0; for (int i = 0; i < MAX_ID; i++) n += g_done[i];
    if (!g_on) { SWSE_Printf(g_con, g_self, "modelfix: off - `features modelfix on`"); return; }
    if (!g_slot) SWSE_Printf(g_con, g_self, "modelfix: has not found where the game makes its programs - nothing is changed");
    else SWSE_Printf(g_con, g_self, "modelfix: %d character program(s) repaired", n);
    SWSE_Printf(g_con, g_self, g_sleg ? "  the Giant Sleg is in this level, at 3.95 times its model (the game's own: 4)" : "  no Giant Sleg in this level");
}
static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    SWSEGameInfo gi; memset(&gi, 0, sizeof(gi)); gi.size = sizeof(gi);
    if (g_mem->GameInfo(&gi) != SWSE_OK || gi.timeDateStamp != GAME_STAMP) { SWSE_Msg(msg, len, "modelfix: this is not the Steam build it knows - left off"); return 0; }
    g_on = true; g_tick = 0; memset(g_done, 0, sizeof(g_done));
    SWSE_Msg(msg, len, "big characters keep their shape - `modelfix` shows the state");
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) {
    g_on = false; Size(false);
    if (g_slot) { if (*g_slot == (uint32_t)MyString) *g_slot = (uint32_t)g_string; Sweep(false); }
    g_slot = NULL;
    SWSE_Msg(msg, len, "characters as the game draws them");
    return 1;
}

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion = SWSE_PLUGIN_API_VERSION; info->name = "modelfix"; info->version = SWSE_MAKE_VERSION(1, 1, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0); info->description = "the Giant Sleg in one piece";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_log  = SWSE_GET(swse, SWSELogAPI,     SWSE_IFACE_LOG,     1);
    g_mem  = SWSE_GET(swse, SWSEMemoryAPI,  SWSE_IFACE_MEMORY,  1);
    g_game = SWSE_GET(swse, SWSEGameAPI,    SWSE_IFACE_GAME,    1);
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,    SWSE_IFACE_FRAME,    1);
    const SWSEFeaturesAPI* feat  = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_con || !g_mem || !g_game || !frame || !feat) return 0;
    SWSECommandDesc c; memset(&c, 0, sizeof(c)); c.size = sizeof(c); c.name = "modelfix"; c.fn = Cmd; c.help = "modelfix - how many character programs are repaired";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, NULL) != SWSE_OK) return 0;
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}
