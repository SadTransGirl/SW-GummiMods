// framecap.cpp - a working frame rate limit for Stranger's Wrath HD (SWSE plugin).
//
// The launcher's "max fps" is stored by the game and never read again, so the
// game runs as fast as it can, or at the screen's rate with vsync. Well above
// 60 fps Stranger sticks to the ground and does not start running. This holds
// the frame rate just before each frame is shown. It touches nothing in the game.

#include "swse_plugin_api.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#endif

static SWSEPluginHandle      g_self;
static const SWSEConsoleAPI* g_con;
static const SWSEModsAPI*    g_mods;

static double    g_limit = 60;           // 0 = no limit
static double    g_freq;                 // clock ticks per ms
static double    g_next;                 // when the next frame may be shown, ms
static double    g_last;                 // when the last one was
static HANDLE    g_timer;
static HMODULE   g_winmm;                // only without the precise timer: Sleep to 1 ms

#define N_HIST 600
static float     g_frame[N_HIST], g_busy[N_HIST];
static unsigned  g_n;

static double Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart / g_freq; }

static void WaitUntil(double when) {
    // Sleep through most of it, then spin the last bit: a sleep can overrun.
    for (;;) {
        double left = when - Now();
        if (left <= 0) return;
        if (left > 1.5) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((left - 1.0) * 10000);
            if (g_timer && SetWaitableTimer(g_timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(g_timer, 100);
            else if (left > 2.5) Sleep(1);
            else YieldProcessor();
        } else YieldProcessor();
    }
}

static void SWSE_CALL OnTick(const SWSEFrameInfo*, void*) {
    double now = Now(), busy = now - g_last;
    if (g_limit > 0) {
        double period = 1000.0 / g_limit;
        // On time: keep to the grid, so small errors do not add up. After a slow
        // frame: start a new grid, and do not rush frames to catch up.
        if (now > g_next + period) g_next = now;
        else { WaitUntil(g_next); }
        g_next += period;
    }
    double shown = Now();
    if (g_last > 0) {
        g_frame[g_n % N_HIST] = (float)(shown - g_last);
        g_busy[g_n % N_HIST] = (float)busy;
        g_n++;
    }
    g_last = shown;
}

static void SetLimit(double v) {
    if (!(v > 0)) v = 0;
    else if (v < 20) v = 20;             // below 15 the game runs in slow motion
    else if (v > 500) v = 500;
    g_limit = v; g_next = 0; g_n = 0;
}

static void ReadFileSettings() {
    char dir[260], path[300], buf[2048]; DWORD n = 0;
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\framecap.txt", dir);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(h, buf, sizeof(buf) - 1, &n, 0)) n = 0;
    CloseHandle(h); buf[n] = 0;
    for (char* l = strtok(buf, "\r\n"); l; l = strtok(NULL, "\r\n")) {
        while (*l == ' ' || *l == '\t') l++;
        if (_strnicmp(l, "limit", 5)) continue;
        char* e = strchr(l, '=');
        if (e) SetLimit(atof(e + 1));
    }
}

static void SWSE_CALL Cmd(int32_t argc, const char* const* argv, void*) {
    if (argc > 1) {
        if (!lstrcmpiA(argv[1], "reload")) ReadFileSettings();
        else if (!lstrcmpiA(argv[1], "off")) SetLimit(0);
        else if (atof(argv[1]) > 0) SetLimit(atof(argv[1]));
        else { SWSE_Printf(g_con, g_self, "framecap | framecap <fps> | framecap off | framecap reload"); return; }
        if (g_limit > 0) SWSE_Printf(g_con, g_self, "framecap: %.4g fps for this session - set it in framecap.txt to keep it", g_limit);
        else SWSE_Printf(g_con, g_self, "framecap: no limit for this session");
        return;
    }
    unsigned n = g_n < N_HIST ? g_n : N_HIST;
    if (g_limit > 0) SWSE_Printf(g_con, g_self, "framecap: limit %.4g fps", g_limit);
    else SWSE_Printf(g_con, g_self, "framecap: no limit");
    if (n < 30) { SWSE_Printf(g_con, g_self, "  not enough frames measured yet"); return; }
    static float f[N_HIST]; double sum = 0, busy = 0, late = 0;
    for (unsigned i = 0; i < n; i++) {
        f[i] = g_frame[i]; sum += g_frame[i]; busy += g_busy[i];
        if (g_limit > 0 && g_frame[i] > 1100.0 / g_limit) late++;
    }
    std::sort(f, f + n);
    SWSE_Printf(g_con, g_self, "  last %u frames: %.1f fps on average, slowest 1%% at %.1f fps, worst frame %.1f ms",
                n, 1000 * n / sum, 1000 / f[n - 1 - n / 100], f[n - 1]);
    if (g_limit > 0) SWSE_Printf(g_con, g_self, "  the PC needed %.1f of the %.1f ms per frame; %.0f%% of frames were late", busy / n, 1000 / g_limit, 100 * late / n);
}

static void SWSE_CALL OnReload(uint32_t, const void*, void*) { ReadFileSettings(); }

static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    LARGE_INTEGER fr; QueryPerformanceFrequency(&fr); g_freq = fr.QuadPart / 1000.0;
    if (!g_timer) g_timer = CreateWaitableTimerExA(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!g_timer && !g_winmm && (g_winmm = LoadLibraryA("winmm.dll")) != NULL) {
        typedef UINT (WINAPI* Begin_t)(UINT);
        Begin_t b = (Begin_t)(void*)GetProcAddress(g_winmm, "timeBeginPeriod");
        if (b) b(1);
    }
    g_last = 0; SetLimit(60); ReadFileSettings();
    SWSE_Msg(msg, len, g_limit > 0 ? "frame rate held at %.4g fps - `framecap` shows how it is going" : "framecap on, without a limit (framecap.txt)", g_limit);
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) { SWSE_Msg(msg, len, "framecap off"); return 1; }

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion     = SWSE_PLUGIN_API_VERSION;
    info->name           = "framecap";
    info->version        = SWSE_MAKE_VERSION(1, 0, 0, 0);
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0);
    info->description    = "a frame rate limit that works (the launcher's does nothing)";
    return 1;
}
SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_mods = SWSE_GET(swse, SWSEModsAPI,    SWSE_IFACE_MODS,    1);
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,    SWSE_IFACE_FRAME,    1);
    const SWSEEventsAPI*   ev    = SWSE_GET(swse, SWSEEventsAPI,   SWSE_IFACE_EVENTS,   1);
    const SWSEFeaturesAPI* feat  = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_con || !g_mods || !frame || !ev || !feat) return 0;
    SWSECommandDesc c; memset(&c, 0, sizeof(c));
    c.size = sizeof(c); c.name = "framecap"; c.fn = Cmd;
    c.help = "framecap [<fps> | off | reload] - the frame rate limit, and how steady it is";
    if (g_con->RegisterCommand(g_self, &c) != SWSE_OK) return 0;
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, NULL) != SWSE_OK) return 0;
    ev->Subscribe(g_self, SWSE_EV_MODS_RELOADED, OnReload, NULL);
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}
