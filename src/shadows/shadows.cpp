// shadows.cpp - steadier shadows in Stranger's Wrath HD (SWSE plugin).
//
// Shadows flicker in patches of fine stripes on hats, cloth and walls: surfaces
// that shade themselves by mistake. The game guards against that by drawing the
// shadow picture a little further away (glPolygonOffset), by a fixed distance
// only - the part that grows with the slant of a surface is 0. As it fits the
// shadow picture to the camera anew every frame, the mistake comes and goes.
// This sets the slant part. Two numbers in the game's data, never code; only its
// shadow pass (0x5D32C0) reads them.
#include "swse_plugin_api.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GAME_STAMP  0x508AA980u
#define RVA_SLOPE   0x5D53D4u            // float, the game's own: 0
#define RVA_OFFSET  0x3FF210u            // float, the game's own: 494
static const float kSlope0 = 0, kOffset0 = 494;

static SWSEPluginHandle      g_self;
static const SWSEConsoleAPI* g_con;
static const SWSEMemoryAPI*  g_mem;
static const SWSEModsAPI*    g_mods;
static uint32_t g_base;
static float    g_slope, g_offset;

static float Clamp(float v, float lo, float hi) { return v >= lo ? (v <= hi ? v : hi) : lo; }
static bool Put(float slope, float offset) {
    return g_mem->Write(g_base + RVA_SLOPE, &slope, 4) == SWSE_OK && g_mem->Write(g_base + RVA_OFFSET, &offset, 4) == SWSE_OK;
}
static void Load() {
    char dir[260], path[300], line[200];
    g_slope = 3; g_offset = kOffset0;
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\shadows.txt", dir);
    FILE* f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char k[32]; float v;
        if (sscanf(line, " %31[a-z] = %f", k, &v) != 2) continue;
        if (!strcmp(k, "slope")) g_slope = Clamp(v, 0, 50); else if (!strcmp(k, "offset")) g_offset = Clamp(v, 0, 100000);
    }
    fclose(f);
}
static void SWSE_CALL Cmd(int32_t argc, const char* const* argv, void*) {
    if (argc > 1) {
        char* end; float v = (float)strtod(argv[1], &end);
        if (end == argv[1]) { SWSE_Printf(g_con, g_self, "shadows | shadows <slope, 0 to 50> | shadows <slope> <offset>"); return; }
        g_slope = Clamp(v, 0, 50);
        if (argc > 2) g_offset = Clamp((float)atof(argv[2]), 0, 100000);
        Put(g_slope, g_offset);
        SWSE_Printf(g_con, g_self, "shadows: slope %g, offset %g for this session - shadows.txt keeps it", g_slope, g_offset);
        return;
    }
    float s = -1, o = -1;
    g_mem->Read(g_base + RVA_SLOPE, &s, 4); g_mem->Read(g_base + RVA_OFFSET, &o, 4);
    SWSE_Printf(g_con, g_self, "shadows: slope %g, offset %g (the game's own: 0, 494)", s, o);
    SWSE_Printf(g_con, g_self, "  still flickering: a higher slope, `shadows 6`. Shadows coming loose from feet: a lower one, `shadows 1.5`");
}
static void SWSE_CALL OnReload(uint32_t, const void*, void*) { Load(); Put(g_slope, g_offset); }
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
    SWSE_Msg(msg, len, "steadier shadows on, slope %g - `shadows <number>` tunes it", g_slope);
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) { Put(kSlope0, kOffset0); SWSE_Msg(msg, len, "shadows as the game draws them"); return 1; }

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion = SWSE_PLUGIN_API_VERSION; info->name = "shadows"; info->version = SWSE_MAKE_VERSION(1, 0, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0); info->description = "stops shadows flickering on hats, cloth and walls";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_mem  = SWSE_GET(swse, SWSEMemoryAPI,  SWSE_IFACE_MEMORY,  1);
    g_mods = SWSE_GET(swse, SWSEModsAPI,    SWSE_IFACE_MODS,    1);
    const SWSEEventsAPI*   ev   = SWSE_GET(swse, SWSEEventsAPI,   SWSE_IFACE_EVENTS,   1);
    const SWSEFeaturesAPI* feat = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_con || !g_mem || !g_mods || !ev || !feat) return 0;
    SWSECommandDesc c; memset(&c, 0, sizeof(c)); c.size = sizeof(c); c.name = "shadows"; c.fn = Cmd; c.help = "shadows [<slope> [<offset>]] - against flickering shadows";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    ev->Subscribe(g_self, SWSE_EV_MODS_RELOADED, OnReload, NULL);
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}
