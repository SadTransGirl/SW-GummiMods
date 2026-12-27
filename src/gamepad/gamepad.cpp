// gamepad.cpp - controller support for Stranger's Wrath HD, as an SWSE plugin.
//
// The game's own pad support reads both triggers from one DirectInput axis and
// misreads it (constant firing). This plugin leaves that path alone: it reads
// the pad itself, through Steam Input actions and XInput, and plays the game
// through its keyboard-and-mouse path with SendInput. Movement is analog:
// the stick goes into the numbers the game keeps for a joystick. That and the
// on-screen button names change data in the game, never code.
//
// Everything runs in SWSE's TICK callback on the render thread.

#include "swse_plugin_api.h"
#include <windows.h>
#include <shlobj.h>
#include <GL/gl.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static SWSEPluginHandle      g_self;
static const SWSELogAPI*     g_log;
static const SWSEConsoleAPI* g_con;
static const SWSEGameAPI*    g_game;
static const SWSEModsAPI*    g_mods;
static const SWSEMemoryAPI*  g_mem;

// ---------------------------------------------------------------------------
//  game actions: the names config.txt uses, and the key each one is on
// ---------------------------------------------------------------------------
enum Action {
    A_FORWARD, A_BACKWARD, A_LEFTSTRAFE, A_RIGHTSTRAFE,
    A_JUMP, A_CAMERA, A_BOUNTY, A_PUNCH, A_SHAKE, A_RELOAD, A_PAUSE, A_INVENTORY,
    A_ZOOM, A_FIRE1, A_FIRE2, A_LEFT, A_RIGHT, A_UP, A_DOWN, A_SELECT,
    A_AMMOLEFT, A_AMMORIGHT, A_AMMOUP, A_AMMODOWN, A_QUICKSAVE, A_QUICKLOAD,
    A_FINE,                         // ours: slows the camera while held, no key
    A_GYRO,                         // ours: gyro on (or off) while held, no key
    A_GYROTOGGLE,                   // ours: each press switches gyro off or on, no key
    A_COUNT
};
// The fallback is used only when config.txt has no answer. Actions whose
// default key is not known for certain have none: `pad` lists them.
static const struct { const char* name; const char* fallback; } kActions[A_COUNT] = {
    { "forward", "W" }, { "backward", "S" }, { "strafeleft", "A" }, { "straferight", "D" },
    { "jump", "SPACE" }, { "camera", "" }, { "bounty", "" }, { "punch", "Q" }, { "shake", "" },
    { "reload", "" }, { "pause", "ESCAPE" }, { "inventory", "" }, { "zoom", "" },
    { "fire1", "MOUSE1" }, { "fire2", "MOUSE2" }, { "left", "" }, { "right", "" }, { "up", "" },
    { "down", "" }, { "select", "" }, { "ammoleft", "" }, { "ammoright", "" }, { "ammoup", "" },
    { "ammodown", "" }, { "quicksave", "" }, { "quickload", "" }, { "fine", "" }, { "gyro", "" },
    { "gyro_toggle", "" },
};
static int FindAction(const char* n) {
    for (int i = 0; i < A_COUNT; i++) if (!lstrcmpiA(kActions[i].name, n)) return i;
    return -1;
}

// An output is a virtual key (1..255) or one of these.
enum { OUT_NONE = 0, OUT_MOUSE1 = 256, OUT_MOUSE5 = 260, OUT_WHEELUP, OUT_WHEELDOWN, OUT_COUNT };

static int  g_key[A_COUNT];              // the output each action is on
static char g_keyText[A_COUNT][24];      // as written in config.txt, for `pad`

static int ParseKey(const char* text) {
    char s[24]; int n = 0;
    if (text[0] && !text[1]) {           // one character: a letter, digit or punctuation key
        unsigned char c = (unsigned char)toupper((unsigned char)text[0]);
        if (isalnum(c)) return c;
        SHORT v = VkKeyScanA((char)c);
        return v == -1 ? OUT_NONE : (v & 0xFF);
    }
    for (; *text && n < (int)sizeof(s) - 1; text++)
        if (*text != ' ' && *text != '_' && *text != '-') s[n++] = (char)toupper((unsigned char)*text);
    s[n] = 0;
    if (!strncmp(s, "MOUSE", 5) && s[5] >= '1' && s[5] <= '5' && !s[6]) return OUT_MOUSE1 + (s[5] - '1');
    if (s[0] == 'F' && isdigit((unsigned char)s[1])) {
        int f = atoi(s + 1);
        return f >= 1 && f <= 24 ? VK_F1 + f - 1 : OUT_NONE;
    }
    static const struct { const char* n; int o; } k[] = {
        {"SPACE",VK_SPACE},{"SPACEBAR",VK_SPACE},{"ESCAPE",VK_ESCAPE},{"ESC",VK_ESCAPE},
        {"RETURN",VK_RETURN},{"ENTER",VK_RETURN},{"TAB",VK_TAB},{"BACKSPACE",VK_BACK},{"BACK",VK_BACK},
        {"SHIFT",VK_SHIFT},{"LSHIFT",VK_SHIFT},{"LEFTSHIFT",VK_SHIFT},{"RSHIFT",VK_RSHIFT},{"RIGHTSHIFT",VK_RSHIFT},
        {"CTRL",VK_CONTROL},{"CONTROL",VK_CONTROL},{"LCTRL",VK_CONTROL},{"LCONTROL",VK_CONTROL},
        {"LEFTCTRL",VK_CONTROL},{"LEFTCONTROL",VK_CONTROL},{"RCTRL",VK_RCONTROL},{"RCONTROL",VK_RCONTROL},
        {"RIGHTCTRL",VK_RCONTROL},{"RIGHTCONTROL",VK_RCONTROL},{"ALT",VK_MENU},{"LALT",VK_MENU},
        {"LEFTALT",VK_MENU},{"RALT",VK_RMENU},{"RIGHTALT",VK_RMENU},{"CAPSLOCK",VK_CAPITAL},{"CAPS",VK_CAPITAL},
        {"LEFT",VK_LEFT},{"RIGHT",VK_RIGHT},{"UP",VK_UP},{"DOWN",VK_DOWN},
        {"LEFTARROW",VK_LEFT},{"RIGHTARROW",VK_RIGHT},{"UPARROW",VK_UP},{"DOWNARROW",VK_DOWN},
        {"ARROWLEFT",VK_LEFT},{"ARROWRIGHT",VK_RIGHT},{"ARROWUP",VK_UP},{"ARROWDOWN",VK_DOWN},
        {"INSERT",VK_INSERT},{"INS",VK_INSERT},{"DELETE",VK_DELETE},{"DEL",VK_DELETE},{"HOME",VK_HOME},{"END",VK_END},
        {"PAGEUP",VK_PRIOR},{"PGUP",VK_PRIOR},{"PRIOR",VK_PRIOR},{"PAGEDOWN",VK_NEXT},{"PGDN",VK_NEXT},{"NEXT",VK_NEXT},
        {"COMMA",VK_OEM_COMMA},{"PERIOD",VK_OEM_PERIOD},{"MINUS",VK_OEM_MINUS},{"EQUALS",VK_OEM_PLUS},
        {"SEMICOLON",VK_OEM_1},{"SLASH",VK_OEM_2},{"APOSTROPHE",VK_OEM_7},{"BACKSLASH",VK_OEM_5},
        {"LBRACKET",VK_OEM_4},{"RBRACKET",VK_OEM_6},
        {"MULTIPLY",VK_MULTIPLY},{"ADD",VK_ADD},{"SUBTRACT",VK_SUBTRACT},{"DECIMAL",VK_DECIMAL},{"DIVIDE",VK_DIVIDE},
        {"MOUSELEFT",OUT_MOUSE1},{"LMB",OUT_MOUSE1},{"MOUSERIGHT",OUT_MOUSE1+1},{"RMB",OUT_MOUSE1+1},
        {"MOUSEMIDDLE",OUT_MOUSE1+2},{"MMB",OUT_MOUSE1+2},
        {"MOUSEWHEELUP",OUT_WHEELUP},{"WHEELUP",OUT_WHEELUP},{"MWHEELUP",OUT_WHEELUP},{"MOUSEWHEEL+",OUT_WHEELUP},
        {"MOUSEWHEELDOWN",OUT_WHEELDOWN},{"WHEELDOWN",OUT_WHEELDOWN},{"MWHEELDOWN",OUT_WHEELDOWN},
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(k[i].n, s)) return k[i].o;
    if (!strncmp(s, "NUMPAD", 6) && isdigit((unsigned char)s[6]) && !s[7]) return VK_NUMPAD0 + (s[6] - '0');
    return OUT_NONE;
}

static void SetKey(int a, const char* text) {
    lstrcpynA(g_keyText[a], text, sizeof(g_keyText[a]));
    g_key[a] = text[0] ? ParseKey(text) : OUT_NONE;
}

// ---- the game's config.txt --------------------------------------------------
// name="VALUE" pairs; config="..." starts the bindings of one input device. The
// keyboard's is the one whose `forward` is not a JOY input.
static char g_cfgPath[MAX_PATH], g_cfgSection[80];
static char g_cfgActive[80];             // controller="...", the profile picked in the launcher

static char* ReadWhole(const char* path) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(h, 0), got = 0;
    char* b = n < 4u * 1024 * 1024 ? (char*)malloc(n + 1) : NULL;
    if (b && !ReadFile(h, b, n, &got, 0)) got = 0;
    CloseHandle(h);
    if (b) b[got] = 0;
    return b;
}

static int CopyLen(ptrdiff_t n, size_t cap) { return n < (ptrdiff_t)cap ? (int)n : (int)cap; }

struct Section { char name[80]; char val[A_COUNT][24]; };

static bool KeyboardSection(const Section& s) {
    return s.val[A_FORWARD][0] && _strnicmp(s.val[A_FORWARD], "JOY", 3) != 0;
}
static bool NamedKeyboard(const Section& s) {
    char l[80]; lstrcpynA(l, s.name, sizeof(l)); CharLowerA(l);
    return strstr(l, "keyboard") != NULL;
}

static bool LoadGameConfig(const char* path) {
    char* text = ReadWhole(path);
    if (!text) return false;
    static Section cur, best;
    memset(&cur, 0, sizeof(cur)); memset(&best, 0, sizeof(best));
    bool have = false;
    const char* p = text;
    for (;;) {
        const char* q = strchr(p, '"');
        const char* e = q ? strchr(q + 1, '"') : NULL;
        char name[32] = "", val[80] = "";
        if (e) {
            const char* t = q;
            while (t > p && (t[-1] == ' ' || t[-1] == '\t')) t--;
            bool eq = t > p && t[-1] == '=';
            if (eq) {
                t--;
                while (t > p && (t[-1] == ' ' || t[-1] == '\t')) t--;
                const char* s = t;
                while (s > p && (isalnum((unsigned char)s[-1]) || s[-1] == '_')) s--;
                lstrcpynA(name, s, CopyLen(t - s + 1, sizeof(name)));
            }
            lstrcpynA(val, q + 1, CopyLen(e - q, sizeof(val)));
        }
        if (!e || !lstrcmpiA(name, "config")) {              // a section ends
            if (KeyboardSection(cur) && (!have || (NamedKeyboard(cur) && !NamedKeyboard(best)))) {
                best = cur; have = true;
            }
            if (!e) break;
            memset(&cur, 0, sizeof(cur));
            lstrcpynA(cur.name, val, sizeof(cur.name));
        } else {
            if (!lstrcmpiA(name, "controller")) lstrcpynA(g_cfgActive, val, sizeof(g_cfgActive));
            int a = FindAction(name);
            if (a >= 0) lstrcpynA(cur.val[a], val, sizeof(cur.val[a]));
        }
        p = e + 1;
    }
    free(text);
    if (!have) return false;
    for (int a = 0; a < A_COUNT; a++) if (best.val[a][0]) SetKey(a, best.val[a]);
    lstrcpynA(g_cfgSection, best.name[0] ? best.name : "(unnamed)", sizeof(g_cfgSection));
    return true;
}

// ---------------------------------------------------------------------------
//  pad buttons and settings (gamepad.txt)
// ---------------------------------------------------------------------------
enum Btn { B_A, B_B, B_X, B_Y, B_LB, B_RB, B_LT, B_RT, B_BACK, B_START, B_LS, B_RS,
           B_DUP, B_DDOWN, B_DLEFT, B_DRIGHT, B_COUNT };
static const struct { const char* name; const char* def; WORD xi; } kBtns[B_COUNT] = {
    { "a", "jump, select", 0x1000 }, { "b", "reload", 0x2000 },
    { "x", "bounty", 0x4000 },       { "y", "shake", 0x8000 },
    { "lb", "fine", 0x0100 },        { "rb", "zoom", 0x0200 },
    { "lt", "fire1", 0 },            { "rt", "fire2", 0 },
    { "back", "inventory", 0x0020 }, { "start", "pause", 0x0010 },
    { "ls", "punch", 0x0040 },       { "rs", "camera", 0x0080 },
    { "dup", "up, ammoup", 0x0001 }, { "ddown", "down, ammodown", 0x0002 },
    { "dleft", "left, ammoleft", 0x0004 }, { "dright", "right, ammoright", 0x0008 },
};
static unsigned g_map[B_COUNT];          // actions per button, one bit each

static struct Settings {
    float speed, sensX, sensY, fine, curve, dzLeft, dzRight, trigger, rumble, pad, gyro;
    int  gyroAim, style;
    bool invertY, padInvertY, gyroInvertX, gyroInvertY, steam, xinput, prompts, analog, icons;
} S;
enum { GYRO_OFF, GYRO_FIRST, GYRO_ALWAYS, GYRO_HOLD };
enum { STYLE_AUTO, STYLE_XBOX, STYLE_PS, STYLE_STEAM };
static const char* kStyle[] = { "auto", "xbox", "playstation", "steam" };
static const char* kGyro[] = { "off", "first", "always", "hold" };
static const Settings kDefaults = {
    1800.0f, 1.0f, 0.75f, 0.4f, 1.8f, 0.24f, 0.15f, 0.25f, 1.0f, 1.0f, 2.5f,
    GYRO_FIRST, STYLE_AUTO, false, false, false, false, true, true, true, true, true };

static unsigned ParseActions(const char* list, const char* where) {
    unsigned bits = 0;
    char b[128]; lstrcpynA(b, list, sizeof(b));
    for (char* t = strtok(b, ", \t"); t; t = strtok(NULL, ", \t")) {
        int a = FindAction(t);
        if (a >= 0) bits |= 1u << a;
        else if (lstrcmpiA(t, "none")) SWSE_Printf(g_con, g_self, "gamepad.txt: '%s' is not an action (%s)", t, where);
    }
    return bits;
}
static bool IsOn(const char* v) { return !lstrcmpiA(v, "on") || !lstrcmpiA(v, "yes") || !lstrcmpiA(v, "1") || !lstrcmpiA(v, "true"); }

static void ApplySetting(char* k, char* v) {
    static const struct { const char* n; float Settings::*f; float lo, hi; } nums[] = {
        { "look_speed", &Settings::speed, 50, 20000 }, { "sens_x", &Settings::sensX, 0.05f, 10 },
        { "sens_y", &Settings::sensY, 0.05f, 10 },     { "fine", &Settings::fine, 0.05f, 1 },
        { "curve", &Settings::curve, 1, 4 },           { "deadzone_left", &Settings::dzLeft, 0, 0.9f },
        { "deadzone_right", &Settings::dzRight, 0, 0.9f }, { "trigger", &Settings::trigger, 0.05f, 0.95f },
        { "rumble", &Settings::rumble, 0, 1 },         { "gyro_speed", &Settings::gyro, 0.1f, 20 },
        { "trackpad", &Settings::pad, 0.01f, 50 },    { "gyro", &Settings::pad, 0.01f, 50 },   // its name before 0.5
    };
    for (size_t i = 0; i < sizeof(nums) / sizeof(nums[0]); i++)
        if (!lstrcmpiA(k, nums[i].n)) {
            float f = (float)atof(v);
            if (!(f >= nums[i].lo)) f = nums[i].lo;
            if (f > nums[i].hi) f = nums[i].hi;
            S.*nums[i].f = f;
            return;
        }
    if (!lstrcmpiA(k, "invert_y"))      { S.invertY = IsOn(v); return; }
    if (!lstrcmpiA(k, "trackpad_invert_y")) { S.padInvertY = IsOn(v); return; }
    if (!lstrcmpiA(k, "gyro_invert_x")) { S.gyroInvertX = IsOn(v); return; }
    if (!lstrcmpiA(k, "gyro_invert_y")) { S.gyroInvertY = IsOn(v); return; }
    if (!lstrcmpiA(k, "icon_style")) {
        for (int i = 0; i < 4; i++) if (!lstrcmpiA(v, kStyle[i])) { S.style = i; return; }
        if (!lstrcmpiA(v, "ps")) { S.style = STYLE_PS; return; }
        SWSE_Printf(g_con, g_self, "gamepad.txt: icon_style is auto, xbox, playstation or steam, not '%s'", v);
        return;
    }
    if (!lstrcmpiA(k, "gyro_aim")) {
        for (int i = 0; i < 4; i++) if (!lstrcmpiA(v, kGyro[i])) { S.gyroAim = i; return; }
        SWSE_Printf(g_con, g_self, "gamepad.txt: gyro_aim is off, first, always or hold, not '%s'", v);
        return;
    }
    if (!lstrcmpiA(k, "steam_input"))   { S.steam = IsOn(v); return; }
    if (!lstrcmpiA(k, "xinput"))        { S.xinput = IsOn(v); return; }
    if (!lstrcmpiA(k, "prompts"))       { S.prompts = IsOn(v); return; }
    if (!lstrcmpiA(k, "analog"))        { S.analog = IsOn(v); return; }
    if (!lstrcmpiA(k, "icons"))         { S.icons = IsOn(v); return; }
    if (!lstrcmpiA(k, "ammo_wheel") || !lstrcmpiA(k, "wheel_dpad")) return;   // gone since 0.8
    if (!_strnicmp(k, "key.", 4)) {
        int a = FindAction(k + 4);
        if (a >= 0) { SetKey(a, v); return; }
    }
    for (int b = 0; b < B_COUNT; b++)
        if (!lstrcmpiA(k, kBtns[b].name)) { g_map[b] = ParseActions(v, k); return; }
    SWSE_Printf(g_con, g_self, "gamepad.txt: unknown setting '%s'", k);
}

static char* Trim(char* s) {
    while (*s == ' ' || *s == '\t') s++;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    return s;
}

static void LoadAll() {
    S = kDefaults;
    for (int a = 0; a < A_COUNT; a++) SetKey(a, kActions[a].fallback);
    for (int b = 0; b < B_COUNT; b++) g_map[b] = ParseActions(kBtns[b].def, kBtns[b].name);

    g_cfgSection[0] = g_cfgActive[0] = 0;
    char docs[MAX_PATH] = "";
    static const char* kDirs[] = { "Stranger's Wrath HD", "Stranger's Wrath" };
    // CSIDL_PERSONAL follows a Documents folder that was moved to OneDrive.
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_PERSONAL, NULL, 0, docs)))
        for (int i = 0; i < 2 && !g_cfgSection[0]; i++) {
            snprintf(g_cfgPath, sizeof(g_cfgPath), "%s\\Oddworld\\%s\\config.txt", docs, kDirs[i]);
            LoadGameConfig(g_cfgPath);
        }

    char dir[260], path[300];
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\gamepad.txt", dir);
    char* text = ReadWhole(path);
    if (!text) return;
    for (char* line = text; line;) {
        char* next = strchr(line, '\n');
        if (next) *next++ = 0;
        char* h = strchr(line, '#');
        if (h) *h = 0;
        char* eq = strchr(line, '=');
        if (eq) { *eq = 0; ApplySetting(Trim(line), Trim(eq + 1)); }
        line = next;
    }
    free(text);
}

// ---------------------------------------------------------------------------
//  what the pads say this frame
// ---------------------------------------------------------------------------
struct PadState {
    unsigned actions;            // one bit per Action
    float mx, my, lx, ly;        // move and look, deadzones applied, -1..1, +y up
    float dx, dy;                // mouse-like look motion (trackpad), +y down
    float yaw, pitch;            // how fast the controller itself turns, degrees/s: right, up
};

static void Radial(float x, float y, float dz, float* ox, float* oy) {
    float m = sqrtf(x * x + y * y);
    if (!(m > dz)) { *ox = *oy = 0; return; }
    float t = (m - dz) / (0.97f - dz);
    if (t > 1) t = 1;
    *ox = x / m * t; *oy = y / m * t;
}
// Two sources can both see one pad: the larger deflection wins, never the sum.
static void Larger(float* x, float* y, float nx, float ny) {
    if (nx * nx + ny * ny > *x * *x + *y * *y) { *x = nx; *y = ny; }
}

// ---- XInput -----------------------------------------------------------------
struct XiPad   { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct XiState { DWORD packet; XiPad pad; };
struct XiVib   { WORD left, right; };
typedef DWORD (WINAPI* XiGet_t)(DWORD, XiState*);
typedef DWORD (WINAPI* XiSet_t)(DWORD, XiVib*);
static XiGet_t g_xiGet; static XiSet_t g_xiSet;
static bool  g_xiOn[4], g_xiTrig[4][2];
static DWORD g_xiProbeAt;
static int   g_xiProbe;
static const char* g_xiDll = "none";

static void XiLoad() {
    if (g_xiGet) return;
    static const char* n[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
    for (int i = 0; i < 3; i++) {
        HMODULE m = LoadLibraryA(n[i]);
        if (!m) continue;
        g_xiGet = (XiGet_t)(void*)GetProcAddress(m, "XInputGetState");
        g_xiSet = (XiSet_t)(void*)GetProcAddress(m, "XInputSetState");
        if (g_xiGet) { g_xiDll = n[i]; return; }
    }
}

static void XiRead(PadState* st, unsigned* rawBtns) {
    if (!g_xiGet) return;
    // Asking an empty slot is slow, so only one is tried, twice a second.
    DWORD now = GetTickCount();
    int probe = -1;
    if (now - g_xiProbeAt >= 500) {
        g_xiProbeAt = now;
        for (int k = 0; k < 4; k++) {
            g_xiProbe = (g_xiProbe + 1) & 3;
            if (!g_xiOn[g_xiProbe]) { probe = g_xiProbe; break; }
        }
    }
    for (int i = 0; i < 4; i++) {
        if (!g_xiOn[i] && i != probe) continue;
        XiState x; memset(&x, 0, sizeof(x));
        bool on = g_xiGet(i, &x) == ERROR_SUCCESS;
        if (on != g_xiOn[i]) {
            g_xiOn[i] = on;
            g_xiTrig[i][0] = g_xiTrig[i][1] = false;
            SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "XInput pad %d %s", i + 1, on ? "connected" : "disconnected");
        }
        if (!on) continue;
        unsigned b = 0;
        for (int k = 0; k < B_COUNT; k++) if (x.pad.buttons & kBtns[k].xi) b |= 1u << k;
        // The two triggers, each on its own axis, with a little hysteresis.
        const BYTE tv[2] = { x.pad.lt, x.pad.rt };
        for (int t = 0; t < 2; t++) {
            float v = tv[t] / 255.0f;
            g_xiTrig[i][t] = v >= (g_xiTrig[i][t] ? S.trigger * 0.7f : S.trigger);
            if (g_xiTrig[i][t]) b |= 1u << (B_LT + t);
        }
        *rawBtns |= b;
        for (int k = 0; k < B_COUNT; k++) if (b & (1u << k)) st->actions |= g_map[k];
        float ax, ay;
        Radial(x.pad.lx / 32767.0f, x.pad.ly / 32767.0f, S.dzLeft, &ax, &ay);
        Larger(&st->mx, &st->my, ax, ay);
        Radial(x.pad.rx / 32767.0f, x.pad.ry / 32767.0f, S.dzRight, &ax, &ay);
        Larger(&st->lx, &st->ly, ax, ay);
    }
}

// ---- Steam Input ------------------------------------------------------------
// The game's steam_api.dll is older than ISteamInput, so the interface is asked
// of the running client, steamclient.dll. Slot numbers are from the public
// Steamworks headers; they are the same in SteamInput005, 006 and 007, and
// GetISteamGenericInterface is slot 12 in every SteamClient from 018 on.
typedef unsigned long long u64;
#pragma pack(push, 1)
struct SiDigital { bool state, active; };
struct SiAnalog  { int mode; float x, y; bool active; };
struct SiMotion  { float rot[4], ax, ay, az, vx, vy, vz; };   // x right, y forward, z out of the front
#pragma pack(pop)
enum { SI_INIT = 0, SI_SHUTDOWN = 1, SI_MANIFEST = 2, SI_RUNFRAME = 3, SI_CONTROLLERS = 6, SI_GETSET = 9,
       SI_ACTIVATE = 10, SI_GETDIGITAL = 16, SI_DIGITAL = 17, SI_ORIGINS = 18, SI_GETANALOG = 20, SI_ANALOG = 21,
       SI_ORIGINNAME = 26, SI_MOTION = 29, SI_VIBRATE = 30, SI_PANEL = 36, SI_TYPE = 37, SI_TRANSLATE = 43 };
#define VCALL(ret, obj, slot, ...) ((ret(__thiscall*)(void*, ##__VA_ARGS__))(*(void***)(obj))[slot])

// The names in steam_input\manifest.vdf, and the game actions each one plays.
static const struct { const char* name; unsigned bits; } kSteam[] = {
    { "jump", 1u << A_JUMP | 1u << A_SELECT }, { "camera_mode", 1u << A_CAMERA }, { "bounty", 1u << A_BOUNTY },
    { "punch", 1u << A_PUNCH }, { "shake", 1u << A_SHAKE }, { "reload", 1u << A_RELOAD },
    { "pause", 1u << A_PAUSE }, { "inventory", 1u << A_INVENTORY }, { "zoom", 1u << A_ZOOM },
    { "fire_left", 1u << A_FIRE1 }, { "fire_right", 1u << A_FIRE2 }, { "fine_aim", 1u << A_FINE },
    { "ammo_up", 1u << A_UP | 1u << A_AMMOUP }, { "ammo_down", 1u << A_DOWN | 1u << A_AMMODOWN },
    { "ammo_left", 1u << A_LEFT | 1u << A_AMMOLEFT }, { "ammo_right", 1u << A_RIGHT | 1u << A_AMMORIGHT },
    { "quicksave", 1u << A_QUICKSAVE }, { "quickload", 1u << A_QUICKLOAD }, { "gyro_button", 1u << A_GYRO },
    { "gyro_toggle", 1u << A_GYROTOGGLE },
};
#define N_STEAM ((int)(sizeof(kSteam) / sizeof(kSteam[0])))
static void* g_si;
static u64   g_siSet, g_siDig[N_STEAM], g_siMove, g_siLook, g_siLookMouse;
static u64   g_siPads[16];
static int   g_siPadN, g_siTries;
static DWORD g_siRetryAt;
static char  g_siWhy[160] = "not started";

static void SiHandles() {
    g_siSet = VCALL(u64, g_si, SI_GETSET, const char*)(g_si, "gameplay");
    if (!g_siSet) return;
    for (int i = 0; i < N_STEAM; i++) g_siDig[i] = VCALL(u64, g_si, SI_GETDIGITAL, const char*)(g_si, kSteam[i].name);
    g_siMove      = VCALL(u64, g_si, SI_GETANALOG, const char*)(g_si, "move");
    g_siLook      = VCALL(u64, g_si, SI_GETANALOG, const char*)(g_si, "look");
    g_siLookMouse = VCALL(u64, g_si, SI_GETANALOG, const char*)(g_si, "look_mouse");
}

static void SiStart() {
    HMODULE sc = GetModuleHandleA("steamclient.dll");
    if (!sc) { lstrcpynA(g_siWhy, "Steam is not loaded in the game (start it from Steam)", sizeof(g_siWhy)); return; }
    typedef void* (__cdecl* Create_t)(const char*, int*);
    Create_t create = (Create_t)(void*)GetProcAddress(sc, "CreateInterface");
    void* client = NULL;
    static const char* cv[] = { "SteamClient020", "SteamClient021", "SteamClient023", "SteamClient019", "SteamClient018" };
    for (int i = 0; create && !client && i < 5; i++) client = create(cv[i], NULL);
    if (!client) { lstrcpynA(g_siWhy, "this Steam client offers no SteamClient interface we know", sizeof(g_siWhy)); return; }

    // The game's own Steam session: exported by its steam_api.dll, old or new.
    typedef int (__cdecl* H_t)(void);
    HMODULE api = GetModuleHandleA("steam_api.dll");
    H_t gp = NULL, gu = NULL;
    if (api) {
        gp = (H_t)(void*)GetProcAddress(api, "SteamAPI_GetHSteamPipe");
        gu = (H_t)(void*)GetProcAddress(api, "SteamAPI_GetHSteamUser");
        if (!gp) gp = (H_t)(void*)GetProcAddress(api, "GetHSteamPipe");
        if (!gu) gu = (H_t)(void*)GetProcAddress(api, "GetHSteamUser");
    }
    int pipe = gp ? gp() : 0, user = gu ? gu() : 0;
    if (!pipe || !user) { lstrcpynA(g_siWhy, "the game has no Steam session yet", sizeof(g_siWhy)); return; }

    static const char* iv[] = { "SteamInput006", "SteamInput007", "SteamInput005" };
    void* si = NULL;
    for (int i = 0; !si && i < 3; i++)
        si = VCALL(void*, client, 12, int, int, const char*)(client, user, pipe, iv[i]);
    if (!si) { lstrcpynA(g_siWhy, "this Steam client has no ISteamInput 005-007", sizeof(g_siWhy)); return; }

    char dir[260], path[320];
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\steam_input\\manifest.vdf", dir);
    VCALL(bool, si, SI_INIT, bool)(si, true);
    bool ok = VCALL(bool, si, SI_MANIFEST, const char*)(si, path);
    g_si = si;
    SiHandles();
    lstrcpynA(g_siWhy, ok ? "running" : "Steam refused steam_input\\manifest.vdf", sizeof(g_siWhy));
    SWSE_Logf(g_log, g_self, ok ? SWSE_LOG_INFO : SWSE_LOG_WARN, "Steam Input: %s", g_siWhy);
}

static void SiStop() {
    if (!g_si) return;
    VCALL(bool, g_si, SI_SHUTDOWN)(g_si);
    g_si = NULL; g_siSet = 0; g_siPadN = 0;
    lstrcpynA(g_siWhy, "stopped", sizeof(g_siWhy));
}

// Degrees per second the controller turns, whichever way up it is held: the turn
// around the real vertical counts as yaw, as long as the pad's own axes back it up.
static void Turning(const SiMotion& m, float* yaw, float* pitch) {
    const float k = 2000.0f / 32768.0f;
    float x = m.vx * k, y = m.vy * k, z = m.vz * k;
    float g = sqrtf(m.ax * m.ax + m.ay * m.ay + m.az * m.az), left = z;
    if (g > 1000) {
        float w = (y * m.ay + z * m.az) / g, most = sqrtf(y * y + z * z);
        left = fabsf(w) * 1.41f < most ? w * 1.41f : (w < 0 ? -most : most);
    }
    // Hands are never quite still: ease the last degree or so per second out.
    float v = sqrtf(left * left + x * x), ease = v < 1.5f ? v / 1.5f : 1;
    if (!(v < 4000)) return;                       // not a number, or nonsense
    *yaw = -left * ease; *pitch = x * ease;
}

static void SiRead(PadState* st) {
    DWORD now = GetTickCount();
    if (!g_si) {
        // Steam can come up after us: try every 2 s for the first minute.
        if (g_siTries >= 30 || (g_siTries && now - g_siRetryAt < 2000)) return;
        g_siTries++; g_siRetryAt = now;
        SiStart();
        if (!g_si) return;
    }
    VCALL(void, g_si, SI_RUNFRAME, bool)(g_si, true);
    int n = VCALL(int, g_si, SI_CONTROLLERS, u64*)(g_si, g_siPads);
    if (n < 0) n = 0;
    if (n > 16) n = 16;
    if (n != g_siPadN) SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "Steam Input: %d controller(s)", n);
    g_siPadN = n;
    if (!g_siSet && now - g_siRetryAt >= 1000) {   // the manifest is read asynchronously
        g_siRetryAt = now;
        SiHandles();
    }
    if (S.gyroAim != GYRO_OFF) for (int i = 0; i < n; i++) {
        SiMotion m; memset(&m, 0, sizeof(m));
        VCALL(void*, g_si, SI_MOTION, SiMotion*, u64)(g_si, &m, g_siPads[i]);
        float yaw = 0, pitch = 0;
        Turning(m, &yaw, &pitch);
        Larger(&st->yaw, &st->pitch, yaw, pitch);
    }
    if (!g_siSet) return;
    for (int i = 0; i < n; i++) {
        u64 h = g_siPads[i];
        VCALL(void, g_si, SI_ACTIVATE, u64, u64)(g_si, h, g_siSet);
        // Steam's compiler returns these structs through a hidden pointer, the
        // first stack argument. Written out, it is the same from any compiler.
        for (int k = 0; k < N_STEAM; k++) {
            SiDigital d = { false, false };
            if (g_siDig[k]) VCALL(void*, g_si, SI_DIGITAL, SiDigital*, u64, u64)(g_si, &d, h, g_siDig[k]);
            if (d.state && d.active) st->actions |= kSteam[k].bits;
        }
        float ax, ay;
        SiAnalog a; memset(&a, 0, sizeof(a));
        if (g_siMove) VCALL(void*, g_si, SI_ANALOG, SiAnalog*, u64, u64)(g_si, &a, h, g_siMove);
        if (a.active) { Radial(a.x, a.y, S.dzLeft, &ax, &ay); Larger(&st->mx, &st->my, ax, ay); }
        memset(&a, 0, sizeof(a));
        if (g_siLook) VCALL(void*, g_si, SI_ANALOG, SiAnalog*, u64, u64)(g_si, &a, h, g_siLook);
        if (a.active) { Radial(a.x, a.y, S.dzRight, &ax, &ay); Larger(&st->lx, &st->ly, ax, ay); }
        memset(&a, 0, sizeof(a));
        if (g_siLookMouse) VCALL(void*, g_si, SI_ANALOG, SiAnalog*, u64, u64)(g_si, &a, h, g_siLookMouse);
        if (a.active) { st->dx += a.x; st->dy += a.y; }
    }
}

// ---------------------------------------------------------------------------
//  analog movement
// ---------------------------------------------------------------------------
// The game keeps a number per control: a key, a mouse button, or a joystick
// direction it reads from a DirectInput state block. In keyboard mode it opens no
// joystick, so nobody writes that block. While the stick is out we point the four
// movement controls at the block's X and Y and write the stick there; when it is
// back, the keys return. WASD therefore works whenever the stick is at rest.
#define GAME_STAMP       0x508AA980u
#define RVA_BINDINGS     0x5D54E4u       // -> object; int per control from +0x18: left, right, forward, backward
#define RVA_DI_DEVICE    0x5D54F0u       // the game's own joystick, 0 = none open
#define RVA_DI_X         0x4159C8u       // DIJOYSTATE.lX, lY: -1000..1000, +Y is back
#define BIND_FIRST       0x18
#define AXIS_DEAD        192             // the game drops this much on each axis, then scales the rest
#define AXIS_MAX         1000
static const uint32_t kAxisBind[4] = { 0x133, 0x12D, 0x134, 0x12E };   // JOYAXISX-, X+, Y-, Y+
static uint32_t g_bindAt, g_bindKeys[4]; // where the four numbers are, and the keys they held; 0 = keys in place
static const char* g_moveWhy = "not used yet";

static bool R4(uint32_t a, uint32_t* v) { return g_mem->Read(a, v, 4) == SWSE_OK; }
static bool W4(uint32_t a, uint32_t v)  { return g_mem->Write(a, &v, 4) == SWSE_OK; }

// Where the game is loaded; 0 on a build these addresses were not measured on.
static uint32_t GameBase() {
    static uint32_t base; static bool asked;
    if (!asked && g_mem) {
        SWSEGameInfo gi; memset(&gi, 0, sizeof(gi)); gi.size = sizeof(gi);
        if (g_mem->GameInfo(&gi) == SWSE_OK && gi.timeDateStamp == GAME_STAMP) base = gi.imageBase;
        asked = true;
    }
    return base;
}

static void AnalogStop() {
    if (!g_bindAt) return;
    for (int i = 0; i < 4; i++) {
        uint32_t cur = 0;
        if (R4(g_bindAt + i * 4, &cur) && cur == kAxisBind[i]) W4(g_bindAt + i * 4, g_bindKeys[i]);
    }
    W4(GameBase() + RVA_DI_X, 0); W4(GameBase() + RVA_DI_X + 4, 0);
    g_bindAt = 0;
}

static uint32_t Axis(float v) {
    if (fabsf(v) < 0.002f) return 0;
    int a = AXIS_DEAD + (int)(fabsf(v) * (AXIS_MAX - AXIS_DEAD) + 0.5f);
    if (a > AXIS_MAX) a = AXIS_MAX;
    return (uint32_t)(v < 0 ? -a : a);
}

// true: the stick is in the game. false: the caller plays it on the keys.
static bool AnalogMove(float x, float y) {
    uint32_t base = S.analog ? GameBase() : 0;
    if (!base) { AnalogStop(); g_moveWhy = S.analog ? "keys (not on this build of the game)" : "keys (analog = off)"; return false; }
    if (x == 0 && y == 0) { AnalogStop(); return true; }
    uint32_t obj = 0, dev = 0, cur[4];
    if (!R4(base + RVA_BINDINGS, &obj) || !obj || !R4(base + RVA_DI_DEVICE, &dev)) { g_moveWhy = "keys (bindings not found)"; return false; }
    if (dev) { AnalogStop(); g_moveWhy = "keys (the game has a joystick open - pick Keyboard + Mouse in the launcher)"; return false; }
    if (g_bindAt != obj + BIND_FIRST) {
        // Only take over numbers that are what config.txt says they should be.
        static const int act[4] = { A_LEFTSTRAFE, A_RIGHTSTRAFE, A_FORWARD, A_BACKWARD };
        for (int i = 0; i < 4; i++)
            if (!R4(obj + BIND_FIRST + i * 4, &cur[i]) || cur[i] != (uint32_t)g_key[act[i]]) {
                g_moveWhy = "keys (the game's bindings differ from config.txt)";
                return false;
            }
        memcpy(g_bindKeys, cur, sizeof(cur));
    }
    if (!W4(base + RVA_DI_X, Axis(x)) || !W4(base + RVA_DI_X + 4, Axis(-y))) { g_moveWhy = "keys (cannot write)"; return false; }
    if (g_bindAt != obj + BIND_FIRST) {
        g_bindAt = obj + BIND_FIRST;
        for (int i = 0; i < 4; i++) W4(g_bindAt + i * 4, kAxisBind[i]);
    }
    g_moveWhy = "analog";
    return true;
}

// ---------------------------------------------------------------------------
//  gyro: when it aims, and how far
// ---------------------------------------------------------------------------
#define RVA_CAMERAS      0x636294u       // -> list of camera contexts, the first is the player's
#define CTX_CURRENT      0x0C
#define CTX_CHEAT        0x18            // SWSE's free camera, when it is out
#define RVA_FP_VTABLE    0x365F1Cu       // FirstPersonCamera
#define RVA_CINEMATIC    0x5D5377u       // byte: a cutscene runs
#define RVA_MOUSE_SENS   0x3FE264u       // float: the game's mouse sensitivity factor
#define RVA_FRAME_DT     0x5D5554u       // float: the step the game's cameras move by, 0 when it stands still

static bool FirstPerson() {
    uint32_t base = GameBase(), a = 0, cam = 0, vt = 0;
    if (!base || !R4(base + RVA_CAMERAS, &a) || !a || !R4(a, &a) || !a) return false;
    if (!R4(a + CTX_CHEAT, &cam) || cam || !R4(a + CTX_CURRENT, &cam) || !cam) return false;
    return R4(cam, &vt) && vt == base + RVA_FP_VTABLE;
}
static bool Paused() {
    uint32_t base = GameBase(), dt = 1;
    return base && R4(base + RVA_FRAME_DT, &dt) && !dt;
}
static bool g_gyroOut;                   // switched off with the toggle
static bool GyroActive(unsigned actions) {
    bool held = (actions & (1u << A_GYRO)) != 0;
    if (S.gyroAim == GYRO_OFF) return false;
    if (S.gyroAim == GYRO_HOLD || !GameBase()) return held || (!g_gyroOut && (actions & (1u << A_FINE)));
    if (Paused()) return false;
    uint8_t cine = 0;
    if (g_mem->Read(GameBase() + RVA_CINEMATIC, &cine, 1) == SWSE_OK && cine) return false;
    // The button turns gyro off while held, to put the hands back - and on in third person.
    return (!g_gyroOut && (S.gyroAim == GYRO_ALWAYS || FirstPerson())) != held;
}
// First person turns 90 degrees x 0.002 x sensitivity per mouse count (0x5F8018,
// 0x414CA9), less when zoomed in - so gyro slows down with the zoom by itself.
static float DegPerCount() {
    float f = 1; uint32_t base = GameBase();
    if (!base || g_mem->Read(base + RVA_MOUSE_SENS, &f, 4) != SWSE_OK || !(f >= 0.05f && f <= 10)) f = 1;
    return 0.18f * f;
}

// ---------------------------------------------------------------------------
//  playing it into the game
// ---------------------------------------------------------------------------
#define MIN_HOLD_MS 40          // the game's own thread must see a press between two polls
static bool  g_held[OUT_COUNT], g_stale[OUT_COUNT];
static DWORD g_downAt[OUT_COUNT];
static bool  g_moveDir[4];      // forward, backward, left, right
static float g_fracX, g_fracY;
static bool  g_live;            // were we feeding the game last frame?
static INPUT g_in[64];
static int   g_inN;

static void Flush() { if (g_inN) SendInput(g_inN, g_in, sizeof(INPUT)); g_inN = 0; }
static INPUT* Add(DWORD type) {
    if (g_inN == 64) Flush();
    INPUT* i = &g_in[g_inN++];
    memset(i, 0, sizeof(*i));
    i->type = type;
    return i;
}
static bool Extended(int vk) {
    switch (vk) {
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_INSERT: case VK_DELETE:
    case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT: case VK_RCONTROL: case VK_RMENU: case VK_DIVIDE:
        return true;
    }
    return false;
}
static void Send(int out, bool down) {
    if (out < 256) {
        INPUT* i = Add(INPUT_KEYBOARD);
        i->ki.wVk = (WORD)out;
        i->ki.wScan = (WORD)MapVirtualKeyA(out, MAPVK_VK_TO_VSC);
        i->ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (Extended(out) ? KEYEVENTF_EXTENDEDKEY : 0);
        return;
    }
    if (out >= OUT_WHEELUP) {                       // a wheel has no "up": one notch per press
        if (!down) return;
        INPUT* i = Add(INPUT_MOUSE);
        i->mi.dwFlags = MOUSEEVENTF_WHEEL;
        i->mi.mouseData = (DWORD)(out == OUT_WHEELUP ? WHEEL_DELTA : -WHEEL_DELTA);
        return;
    }
    static const DWORD fl[5][2] = {
        { MOUSEEVENTF_LEFTUP, MOUSEEVENTF_LEFTDOWN }, { MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_RIGHTDOWN },
        { MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_MIDDLEDOWN },
        { MOUSEEVENTF_XUP, MOUSEEVENTF_XDOWN }, { MOUSEEVENTF_XUP, MOUSEEVENTF_XDOWN } };
    int b = out - OUT_MOUSE1;
    INPUT* i = Add(INPUT_MOUSE);
    i->mi.dwFlags = fl[b][down ? 1 : 0];
    if (b >= 3) i->mi.mouseData = b == 3 ? XBUTTON1 : XBUTTON2;
}

static void ReleaseKeys() {
    for (int o = 1; o < OUT_COUNT; o++) if (g_held[o]) { Send(o, false); g_held[o] = false; }
    Flush();
    memset(g_moveDir, 0, sizeof(g_moveDir));
    g_fracX = g_fracY = 0;
}
static void ReleaseAll() { ReleaseKeys(); if (g_mem) AnalogStop(); }

static void Play(const PadState& st, float dtMs, bool resumed) {
    bool want[OUT_COUNT] = { false };
    for (int a = A_JUMP; a < A_FINE; a++) if (st.actions & (1u << a)) want[g_key[a]] = true;
    // A button already down when the game got focus back (or the console closed)
    // was not meant for the game: ignore it until it is let go.
    for (int o = 1; o < OUT_COUNT; o++) {
        if (resumed) g_stale[o] = want[o];
        else if (!want[o]) g_stale[o] = false;
        if (g_stale[o]) want[o] = false;
    }
    bool analog = g_mem && AnalogMove(st.mx, st.my);
    // Otherwise the stick onto four keys, eight directions. A held key lets go a little
    // later than it went down, so the edge between two directions cannot chatter.
    float m = sqrtf(st.mx * st.mx + st.my * st.my);
    const float comp[4] = { st.my, -st.my, -st.mx, st.mx };
    for (int d = 0; d < 4; d++) {
        g_moveDir[d] = !analog && m > 0.05f && comp[d] / m > (g_moveDir[d] ? 0.34f : 0.42f);
        if (g_moveDir[d]) want[g_key[A_FORWARD + d]] = true;
    }
    DWORD now = GetTickCount();
    for (int o = 1; o < OUT_COUNT; o++) {
        if (want[o] && !g_held[o]) { Send(o, true); g_held[o] = true; g_downAt[o] = now; }
        else if (!want[o] && g_held[o] && now - g_downAt[o] >= MIN_HOLD_MS) { Send(o, false); g_held[o] = false; }
    }
    // The camera, as mouse motion. Fractions carry over, so slow turns are smooth.
    if (dtMs > 50) dtMs = 50;             // a hitch must not become a spin
    float r = sqrtf(st.lx * st.lx + st.ly * st.ly);
    if (r > 0) {
        float k = powf(r, S.curve - 1) * S.speed * dtMs / 1000.0f;
        if (st.actions & (1u << A_FINE)) k *= S.fine;
        g_fracX += st.lx * k * S.sensX;
        g_fracY += st.ly * k * S.sensY * (S.invertY ? 1 : -1);
    }
    g_fracX += st.dx * S.pad;
    g_fracY += st.dy * S.pad * (S.padInvertY ? -1 : 1);
    if (GyroActive(st.actions)) {
        float k = S.gyro * dtMs / 1000.0f / DegPerCount();
        g_fracX += st.yaw * k * (S.gyroInvertX ? -1 : 1);
        g_fracY -= st.pitch * k * (S.gyroInvertY ? -1 : 1);
    }
    LONG ix = (LONG)g_fracX, iy = (LONG)g_fracY;
    if (ix || iy) {
        g_fracX -= ix; g_fracY -= iy;
        INPUT* i = Add(INPUT_MOUSE);
        i->mi.dx = ix; i->mi.dy = iy;
        i->mi.dwFlags = MOUSEEVENTF_MOVE;
    }
    Flush();
}

// The game's string hash: CRC-32 of the upper-case name, then of its length.
static uint32_t TextHash(const char* t) {
    uint32_t h = 0xFFFFFFFFu; int n = 0;
    for (;; t++, n++) {
        uint32_t c = *t ? (uint32_t)(unsigned char)toupper((unsigned char)*t) : (uint32_t)(n & 0xFF);
        uint32_t x = (c ^ h) & 0xFF;
        for (int k = 0; k < 8; k++) x = (x & 1) ? (x >> 1) ^ 0xEDB88320u : x >> 1;
        h = (h >> 8) ^ x;
        if (!*t) return h;
    }
}

// ---------------------------------------------------------------------------
//  button icons
// ---------------------------------------------------------------------------
// <I0>..<I14> in a text draw a button icon, found by file name through a table of
// pointers. The PC version still has the table but not the files. It does load
// ten pictures an English game never shows (the HIDDEN and SPOTTED signs in four
// other languages, two PlayStation Move buttons). So: the table gets their names,
// and their textures get our icons - in video memory only. The green A and red B
// are the game's own, read from its difficulty menu; the rest are icons\\*.tga.
#define RVA_ICON_NAMES 0x3FA78Cu
#define N_ICON_NAMES 15
#define N_ICONS 10
static const struct { const char* tga; int btn; const char* path; unsigned print; } kIcons[N_ICONS] = {
    { "a", B_A, "\\data\\textures\\utility\\hidden_iconDE.tga", 0xD7373EC1u },
    { "b", B_B, "\\data\\textures\\utility\\hidden_iconFR.tga", 0x1AFBD145u },
    { "x", B_X, "\\data\\textures\\utility\\hidden_iconSP.tga", 0xA8E9290Du },
    { "y", B_Y, "\\data\\textures\\utility\\hidden_iconIT.tga", 0x4D03F5C6u },
    { "dpad", B_DUP, "\\data\\textures\\utility\\spotted_iconDE.tga", 0x6B845152u },
    { "rs", B_RS, "\\data\\textures\\utility\\spotted_iconFR.tga", 0xA824BCD1u },
    { "ls", B_LS, "\\data\\textures\\utility\\spotted_iconSP.tga", 0x0B55414Fu },
    { "lt", B_LT, "\\data\\textures\\utility\\spotted_iconIT.tga", 0x7539DA20u },
    { "rt", B_RT, "\\data\\textures\\gui\\text_move_button.tga", 0x72C24363u },
    { "rb", B_RB, "\\data\\textures\\gui\\text_trigger_button.tga", 0x97AF45E5u },
};
// Once a level is up the game does not need that table: every level brings its own
// set, linked directly, and it is the PlayStation 3 one. In the PlayStation style
// it stays as it is; in the other two each of its pictures gets one of ours.
#define ART_LB   N_ICONS                 // a picture of ours with no place in the table above
#define N_ARTS   (N_ICONS + 1)
#define PRINT_A  0x5B1B8729u
static const struct { unsigned print; int art; } kSet[] = {      // \data\textures\gui\text_..._button.tga
    { PRINT_A, 0 }, { 0x6EF39DFAu, 1 }, { 0x1F7D9103u, 2 }, { 0x2D7FC04Au, 3 },   // a b x y
    { 0xBDBBCE8Fu, 5 }, { 0x3123C07Cu, 6 },       // Rstick, Lstick
    { 0xEA768F63u, 7 }, { 0x0DA2CA75u, 8 },       // Ltrigger, Rtrigger
    { 0xE9D05085u, 9 }, { 0xC498D4DEu, ART_LB },  // white = R1, black = L1
};
static int    g_style = STYLE_STEAM;     // the one in use, never auto
static GLuint g_setTex;                  // the level's A button: its set is loaded while this lives

static int IconFor(unsigned print) {
    for (int k = 0; k < N_ICONS; k++) if (kIcons[k].print == print) return k;
    if (g_style != STYLE_PS)
        for (size_t k = 0; k < sizeof(kSet) / sizeof(kSet[0]); k++)
            if (kSet[k].print == print) return kSet[k].art;
    return -1;
}
static bool SetLoaded() { return g_setTex && glIsTexture(g_setTex); }
static int StyleNow() {
    if (S.style != STYLE_AUTO) return S.style;
    int type = g_si && g_siPadN > 0 ? VCALL(int, g_si, SI_TYPE, u64)(g_si, g_siPads[0]) : 0;
    if (type == 5 || type == 12 || type == 13) return STYLE_PS;     // PS4, PS3, PS5
    return type == 1 || type == 14 || type == 17 ? STYLE_STEAM : STYLE_XBOX;   // Steam Controller, Deck, Steam Controller 2026
}
// Which of ours each <I..> shows; the numbers keep their original meaning.
static const signed char kIconSlot[N_ICON_NAMES] = { 0, 1, 2, 3, 4, 4, 4, 5, 6, 7, 8, 9, -1, -1, -1 };

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#define GL_DXT3              0x83F2      // what the ten are uploaded as
#define GL_BGRA_             0x80E1
#define GL_UNPACK_BUFFER_    0x88EC
#define GL_UNPACK_BINDING_   0x88EF
#define GL_PACK_BUFFER_      0x88EB
#define GL_PACK_BINDING_     0x88ED
#define GL_TEXTURE_MAX_LEVEL_ 0x813D
#define GL_TEX_FORMAT_       0x1003      // GL_TEXTURE_INTERNAL_FORMAT
typedef void (APIENTRY* GetComp_t)(GLenum, GLint, void*);
typedef void (APIENTRY* SetComp_t)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*);
typedef void (APIENTRY* BindBuf_t)(GLenum, GLuint);
static const SWSEGLAPI* g_glapi;
static GetComp_t g_getComp; static SetComp_t g_setComp; static BindBuf_t g_bindBuf;

struct IconArt { int n; unsigned char* bgra; };
static IconArt g_arts[2][N_ARTS];       // the folders icons and icons/steam
static const IconArt& Art(int i) {        // a picture missing from the Steam set: the Xbox one
    return g_style == STYLE_STEAM && g_arts[1][i].bgra ? g_arts[1][i] : g_arts[0][i];
}
struct Painted { GLuint id; int icon, w, h; unsigned char* was; unsigned print; };   // was: level 0, to put back
static bool    g_ownUpload;              // SWSE reports our own compressed uploads to us as well
static Painted g_paint[64];
static int     g_paintN;
struct Upload { GLuint id; unsigned print; };
static Upload  g_up[64];
static int     g_upN;
static bool    g_scan, g_namesIn;
static uint32_t g_oldNames[N_ICON_NAMES];
static bool g_english = true;
static const char* g_iconWhy = "waiting for the game to load its pictures";

static unsigned Print(const unsigned char* p, int size, int w, int h) {   // SWSE's texture fingerprint
    unsigned f = 2166136261u;
    for (int i = 0; i < size && i < 4096; i++) f = (f ^ p[i]) * 16777619u;
    return f ^ ((unsigned)w * 73856093u) ^ ((unsigned)h * 19349663u);
}

// The original A and B: DXT5, 64x64, in the difficulty menu's archive.
static unsigned char* MenuIcon(const unsigned char* d, uint32_t len, const char* tail) {
    uint32_t pathLen = len > 64 ? *(const uint32_t*)(d + 8) : 0;
    if (!pathLen || pathLen > 260 || *(const uint32_t*)d != 0x3A4B5C6Du) return NULL;
    uint32_t dataAt = *(const uint32_t*)(d + 12 + pathLen), tocEnd = *(const uint32_t*)(d + 16 + pathLen);
    int tl = (int)strlen(tail);
    if (tocEnd > len || tocEnd < 400) return NULL;
    for (uint32_t e = 200; e + 48 < tocEnd; e++) {
        if (memcmp(d + e - tl, tail, tl)) continue;
        for (uint32_t n = tl; n < 120; n++) {               // back to the name's length, then its record
            const uint32_t* h = (const uint32_t*)(d + e - n - 44);
            if (*(const uint32_t*)(d + e - n - 4) != n || h[0] != 0x4DFAA77Eu || h[2] != h[9]) continue;
            const unsigned char* rec = d + e;
            if (rec[13] != 15 || *(const uint32_t*)(rec + 25) != 64 || *(const uint32_t*)(rec + 29) != 64) continue;
            uint32_t at = dataAt + h[3];
            if (at + 4096 > len) return NULL;
            unsigned char* out = (unsigned char*)malloc(64 * 64 * 4);
            for (int b = 0; b < 256 && out; b++) {
                const unsigned char* k = d + at + b * 16;
                int a[8] = { k[0], k[1] };
                for (int i = 1; i < 7; i++) a[i + 1] = a[0] > a[1] ? ((7 - i) * a[0] + i * a[1]) / 7
                                                    : i < 5 ? ((5 - i) * a[0] + i * a[1]) / 5 : i == 5 ? 0 : 255;
                unsigned long long ab = 0;
                for (int i = 0; i < 6; i++) ab |= (unsigned long long)k[2 + i] << (8 * i);
                int c[4][3];
                for (int i = 0; i < 2; i++) {
                    int v = k[8 + i * 2] | k[9 + i * 2] << 8;
                    c[i][0] = (v & 31) * 255 / 31; c[i][1] = (v >> 5 & 63) * 255 / 63; c[i][2] = (v >> 11) * 255 / 31;
                }
                for (int j = 0; j < 3; j++) { c[2][j] = (2 * c[0][j] + c[1][j]) / 3; c[3][j] = (c[0][j] + 2 * c[1][j]) / 3; }
                uint32_t cb = *(const uint32_t*)(k + 12);
                for (int i = 0; i < 16; i++) {
                    unsigned char* o = out + ((b / 16 * 4 + i / 4) * 64 + b % 16 * 4 + i % 4) * 4;
                    const int* q = c[cb >> (2 * i) & 3];
                    o[0] = (unsigned char)q[0]; o[1] = (unsigned char)q[1]; o[2] = (unsigned char)q[2];
                    o[3] = (unsigned char)a[ab >> (3 * i) & 7];
                }
            }
            return out;
        }
    }
    return NULL;
}

static uint32_t FileLen(const char* path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesExA(path, GetFileExInfoStandard, &a) ? a.nFileSizeLow : 0;
}

static void ArtLoad() {
    if (g_arts[0][2].bgra) return;
    char dir[260], path[340];
    if (g_mods->SelfModDir(g_self, dir, sizeof(dir)) == SWSE_OK)
        for (int k = 0; k < 2 * N_ARTS; k++) {
            int i = k % N_ARTS;
            IconArt& art = g_arts[k / N_ARTS][i];
            snprintf(path, sizeof(path), "%s\\icons\\%s%s.tga", dir, k < N_ARTS ? "" : "steam\\", i == ART_LB ? "lb" : kIcons[i].tga);
            uint32_t len = FileLen(path);
            unsigned char* t = len > 18 ? (unsigned char*)ReadWhole(path) : NULL;
            int n = t ? t[12] | t[13] << 8 : 0;
            // 32-bit, uncompressed, square, a power of two, top row first.
            if (t && t[2] == 2 && t[16] == 32 && (t[17] & 0x20) && n == (t[14] | t[15] << 8) && n >= 16 && n <= 512 &&
                !(n & (n - 1)) && len >= 18u + t[0] + n * n * 4) {
                art.bgra = (unsigned char*)malloc(n * n * 4);
                if (art.bgra) { memcpy(art.bgra, t + 18 + t[0], n * n * 4); art.n = n; }
            }
            free(t);
        }
    if (g_mods->GameBinDir(dir, sizeof(dir)) != SWSE_OK) return;
    snprintf(path, sizeof(path), "%s\\..\\data\\global\\global_guidifficulty.smb", dir);
    uint32_t len = FileLen(path);
    unsigned char* d = len ? (unsigned char*)ReadWhole(path) : NULL;
    if (!d) return;
    static const char* nm[2] = { "/textures/4.bmp", "/textures/3.bmp" };
    for (int i = 0; i < 2; i++) {
        unsigned char* px = MenuIcon(d, len, nm[i]);
        if (px) { free(g_arts[0][i].bgra); g_arts[0][i].bgra = px; g_arts[0][i].n = 64; }
    }
    free(d);
}

// Our uploads must not go through whatever the game left bound or set.
struct GlGuard {
    GLint tex, unpack, pack;
    GlGuard() {
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);   glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        tex = unpack = pack = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        if (g_bindBuf) {
            glGetIntegerv(GL_UNPACK_BINDING_, &unpack); glGetIntegerv(GL_PACK_BINDING_, &pack);
            if (unpack) g_bindBuf(GL_UNPACK_BUFFER_, 0);
            if (pack) g_bindBuf(GL_PACK_BUFFER_, 0);
        }
    }
    ~GlGuard() {
        glBindTexture(GL_TEXTURE_2D, tex);
        if (unpack) g_bindBuf(GL_UNPACK_BUFFER_, unpack);
        if (pack) g_bindBuf(GL_PACK_BUFFER_, pack);
        glPopClientAttrib();
    }
};

static void PutArt(const IconArt& a) {                       // every mip, averaged by alpha
    int n = a.n;
    unsigned char* cur = (unsigned char*)malloc(n * n * 4);
    if (!cur) return;
    memcpy(cur, a.bgra, n * n * 4);
    for (int lv = 0;; lv++) {
        glTexImage2D(GL_TEXTURE_2D, lv, GL_RGBA8, n, n, 0, GL_BGRA_, GL_UNSIGNED_BYTE, cur);
        if (n == 1) { glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL_, lv); break; }
        n /= 2;
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
            int sum[4] = { 0, 0, 0, 0 };
            for (int k = 0; k < 4; k++) {
                const unsigned char* q = cur + ((y * 2 + k / 2) * n * 2 + x * 2 + k % 2) * 4;
                for (int j = 0; j < 3; j++) sum[j] += q[j] * q[3];
                sum[3] += q[3];
            }
            unsigned char* o = cur + (y * n + x) * 4;       // never ahead of what is still to be read
            for (int j = 0; j < 3; j++) o[j] = (unsigned char)(sum[3] ? sum[j] / sum[3] : 0);
            o[3] = (unsigned char)(sum[3] / 4);
        }
    }
    free(cur);
}

static void PaintOne(GLuint id, int icon, unsigned print) {                  // under a GlGuard
    GLint w = 0, h = 0, f = 0;
    if (g_paintN == 64)                                      // levels come and go: drop what is gone
        for (int i = 0; i < g_paintN; i++)
            if (!glIsTexture(g_paint[i].id)) { free(g_paint[i].was); g_paint[i--] = g_paint[--g_paintN]; }
    if (!glIsTexture(id) || !Art(icon).bgra || g_paintN == 64) return;
    glBindTexture(GL_TEXTURE_2D, id);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEX_FORMAT_, &f);
    unsigned char* was = NULL;
    if (f == GL_DXT3 && w * h <= 256 * 64 && (was = (unsigned char*)malloc(w * h)) != NULL) g_getComp(GL_TEXTURE_2D, 0, was);
    PutArt(Art(icon));
    Painted p = { id, icon, w, h, was, print };
    g_paint[g_paintN++] = p;
}

static void Forget(GLuint id) {                              // the game reused this texture number
    for (int i = 0; i < g_paintN; i++)
        if (g_paint[i].id == id) { free(g_paint[i].was); g_paint[i] = g_paint[--g_paintN]; i--; }
}

// Inside the game's upload call: note it, act in the next tick.
static void SWSE_CALL OnUpload(uint32_t, const void* data, void*) {
    const SWSETextureUploadEvent* e = (const SWSETextureUploadEvent*)data;
    if (!e || g_ownUpload) return;                           // ours: Forget would free what is being uploaded
    Forget(e->texId);
    if (e->fingerprint == PRINT_A) g_setTex = e->texId;
    else if (e->texId == g_setTex) g_setTex = 0;
    for (int i = 0; i < g_upN; i++) if (g_up[i].id == e->texId) g_up[i--] = g_up[--g_upN];
    if (IconFor(e->fingerprint) >= 0 && g_upN < 64) { Upload u = { e->texId, e->fingerprint }; g_up[g_upN++] = u; }
}

// Textures that were there before we were switched on.
static void Scan() {
    static unsigned char buf[256 * 64];
    for (GLuint id = 1; id < 4096; id++) {
        if (!glIsTexture(id)) continue;
        bool known = false;
        for (int i = 0; i < g_paintN; i++) known = known || g_paint[i].id == id;
        if (known) continue;
        GLint w = 0, h = 0, f = 0;
        glBindTexture(GL_TEXTURE_2D, id);
        if (glGetError() != GL_NO_ERROR) continue;           // a cube map or such
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        if (h != 64 || (w != 64 && w != 256)) continue;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEX_FORMAT_, &f);
        if (f != GL_DXT3) continue;
        g_getComp(GL_TEXTURE_2D, 0, buf);
        unsigned pr = Print(buf, w * h, w, h);
        if (pr == PRINT_A) g_setTex = id;
        int k = IconFor(pr);
        if (k >= 0) PaintOne(id, k, pr);
    }
}

static void IconsOff() {
    uint32_t base = g_mem ? GameBase() : 0;
    if (g_namesIn && base)
        for (int i = 0; i < N_ICON_NAMES; i++) if (kIconSlot[i] >= 0) W4(base + RVA_ICON_NAMES + i * 4, g_oldNames[i]);
    g_namesIn = false;
    if (g_paintN) {
        GlGuard g;
        for (int i = 0; i < g_paintN; i++) {
            Painted& p = g_paint[i];
            if (p.was && glIsTexture(p.id)) {
                glBindTexture(GL_TEXTURE_2D, p.id);
                g_ownUpload = true;
                g_setComp(GL_TEXTURE_2D, 0, GL_DXT3, p.w, p.h, 0, p.w * p.h, p.was);
                g_ownUpload = false;
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL_, 0);   // one level is enough for these
            }
            free(p.was);
        }
    }
    g_paintN = 0; g_scan = true;
}

// true: every icon is in place and the game can find it.
static bool IconsTick() {
    if (!S.icons || !S.prompts || !g_english) { if (g_namesIn || g_paintN) IconsOff(); g_iconWhy = g_english ? "off" : "only with the game in English"; return false; }
    uint32_t base = g_mem ? GameBase() : 0;
    if (!base || !g_glapi) { g_iconWhy = "not on this build of the game"; return false; }
    if (!wglGetCurrentContext()) return false;
    if (!g_getComp) {
        g_getComp = (GetComp_t)g_glapi->GetProc("glGetCompressedTexImage");
        if (!g_getComp) g_getComp = (GetComp_t)g_glapi->GetProc("glGetCompressedTexImageARB");
        g_setComp = (SetComp_t)g_glapi->GetProc("glCompressedTexImage2D");
        g_bindBuf = (BindBuf_t)g_glapi->GetProc("glBindBuffer");
        if (!g_getComp || !g_setComp) { g_getComp = NULL; g_iconWhy = "this graphics driver is too old"; return false; }
        while (glGetError() != GL_NO_ERROR) {}
    }
    int style = StyleNow();
    if (style != g_style) { IconsOff(); g_upN = 0; g_style = style; }       // and the scan paints anew
    if (g_scan || g_upN) {
        GlGuard g;
        int n = g_upN; g_upN = 0;
        for (int i = 0; i < n; i++) {
            int k = IconFor(g_up[i].print);
            if (k >= 0) PaintOne(g_up[i].id, k, g_up[i].print);
        }
        if (g_scan) { g_scan = false; Scan(); }
    }
    static bool ok; static DWORD at;
    DWORD now = GetTickCount();
    if (now - at < 500) return ok;
    at = now; ok = false;
    unsigned have = 0;
    for (int i = 0; i < g_paintN; i++) if (g_paint[i].icon < N_ICONS && g_paint[i].print == kIcons[g_paint[i].icon].print) have |= 1u << g_paint[i].icon;
    if (have != (1u << N_ICONS) - 1) { g_iconWhy = "waiting for the game to load its pictures"; return false; }
    for (int k = 0; k < N_ICONS; k++)
        if (!g_game->ResourceLookup(TextHash(kIcons[k].path))) { g_iconWhy = "waiting for the game to load its pictures"; return false; }
    if (!g_namesIn) {
        // Only take over a table that holds the names we expect.
        char first[48] = "";
        uint32_t p = 0;
        if (!R4(base + RVA_ICON_NAMES, &p) || g_mem->Read(p, first, 40) != SWSE_OK ||
            strcmp(first, "\\data\\textures\\gui\\tooltip_a_button.tga")) { g_iconWhy = "the game's icon table is not as expected"; return false; }
        for (int i = 0; i < N_ICON_NAMES; i++) if (!R4(base + RVA_ICON_NAMES + i * 4, &g_oldNames[i])) return false;
        for (int i = 0; i < N_ICON_NAMES; i++)
            if (kIconSlot[i] >= 0) W4(base + RVA_ICON_NAMES + i * 4, (uint32_t)(uintptr_t)kIcons[kIconSlot[i]].path);
        g_namesIn = true;
        SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "button icons in place (%d textures)", g_paintN);
    }
    // The table can only show our Xbox pictures; for PlayStation ones the level's set must be there.
    if (g_style == STYLE_PS && !SetLoaded()) { g_iconWhy = "waiting for a level"; return false; }
    g_iconWhy = g_style == STYLE_PS ? "PlayStation style" : g_style == STYLE_XBOX ? "Xbox style" : "Steam Controller style";
    return ok = true;
}

// ---------------------------------------------------------------------------
//  button names in the game's own text
// ---------------------------------------------------------------------------
// Texts name a control as <T0>..<T28>. For each, a byte table says which key
// binding to show, or -1: show the string called "t0_a_button" and so on. Those
// strings are found by hash in the text object's sorted {hash, offset} table,
// at chars + offset * 2. So a byte becomes -1 and an offset is made to point at
// our own text (32-bit arithmetic wraps, so it reaches any address). The text
// object keeps every text expanded, for the input mode in +0x24; clearing that
// makes the game expand them again. Measured on the Steam build; SWSE refuses
// writes on any other.
#define RVA_TOKEN_MAP  0x3F7454u
#define RVA_TEXT_INDEX 0x63B6DCu
#define TI_COUNT 0x14
#define TI_TABLE 0x1C
#define TI_CHARS 0x20
#define TI_MODE  0x24
#define N_TOKENS 29
static const signed char kTokenMap[N_TOKENS] = {
    4, 9, 6, 8, -1, -1, -1, -1, -1, 13, 14, 12, 12, 11, 10, 5, 7,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 23 };
// What each token stands for: an action (its button is looked up) or fixed text.
static const struct { int token; const char* key; int action; const char* fixed; int btn; } kTokens[] = {
    { 0, "t0_a_button", A_JUMP, 0, -1 },        { 1, "t1_b_button", A_RELOAD, 0, -1 },
    { 2, "t2_x_button", A_BOUNTY, 0, -1 },      { 3, "t3_y_button", A_SHAKE, 0, -1 },
    { 4, "t4_upDown_dpad", -1, "D-Pad Up/Down", -1 }, { 5, "t5_side_dpad", -1, "D-Pad Left/Right", -1 },
    { 6, "t6_normal_dpad", -1, "D-Pad", B_DUP },   { 7, "t7_move_camera", -1, "Right Stick", B_RS },
    { 8, "t8_move_stranger", -1, "Left Stick", B_LS }, { 9, "t9_left_fire", A_FIRE1, 0, -1 },
    { 10, "t10_right_fire", A_FIRE2, 0, -1 },   { 11, "t11_reset_camera", A_ZOOM, 0, -1 },
    { 12, "t12_zoom", A_ZOOM, 0, -1 },          { 13, "t13_select", A_INVENTORY, 0, -1 },
    { 14, "t14_start", A_PAUSE, 0, -1 },        { 15, "t15_1st3rd", A_CAMERA, 0, -1 },
    { 16, "t16_punch", A_PUNCH, 0, -1 },        { 28, "t28_select", A_SELECT, 0, -1 },
};
#define N_TK ((int)(sizeof(kTokens) / sizeof(kTokens[0])))
static wchar_t  g_name[N_TK][64];        // what the game shows; its offsets point here
static char     g_nameNow[N_TK][48];     // the same without markup, and the icon, to notice a change
static const wchar_t* g_iconNow[N_TK];
static uint32_t g_textObj;               // the text object we changed, 0 = none
static uint32_t g_entry[N_TK], g_oldOfs[N_TK], g_newOfs[N_TK];
static DWORD    g_nameAt;
static const char* g_nameWhy = "waiting for the game's text";

// A button as text: <I..> and the word the original had after it. NULL: no icon for it.
static const wchar_t* IconText(int btn) {
    switch (btn) {
    case B_A: return L"<H0><I0> Button</H>";       case B_B: return L"<H0><I1> Button</H>";
    case B_X: return L"<H0><I2> Button</H>";       case B_Y: return L"<H0><I3> Button</H>";
    case B_LT: return L"<H0><I9> Trigger</H>";    case B_RT: return L"<H0><I10> Trigger</H>";
    case B_LS: return L"<H0><I8> Stick</H>";      case B_RS: return L"<H0><I7> Stick</H>";
    case B_LB: return SetLoaded() ? L"<H0><I12> Button</H>" : NULL;      // not in our table
    case B_RB: return L"<H0><I11> Button</H>";    case B_DUP: return L"<H0><I6> D-Pad</H>";
    }
    return NULL;
}
// Steam's name for a button in Xbox terms, as one of ours.
static int XboxButton(int o) {
    static const struct { int from, to, btn; } m[] = { { 153, 153, B_A }, { 154, 154, B_B }, { 155, 155, B_X }, { 156, 156, B_Y },
        { 157, 157, B_LB }, { 158, 158, B_RB }, { 161, 162, B_LT }, { 163, 164, B_RT }, { 166, 166, B_LS }, { 172, 172, B_RS } };
    for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) if (o >= m[i].from && o <= m[i].to) return m[i].btn;
    return -1;
}

static void ButtonName(int action, char* out, int len, int* btn) {
    out[0] = 0; *btn = -1;
    // Steam knows the button on this very pad, whatever the player bound it to.
    if (g_si && g_siSet && g_siPadN > 0)
        for (int k = 0; k < N_STEAM; k++) {
            if (!(kSteam[k].bits & (1u << action)) || !g_siDig[k]) continue;
            int o[8] = { 0 };
            int n = VCALL(int, g_si, SI_ORIGINS, u64, u64, u64, int*)(g_si, g_siPads[0], g_siSet, g_siDig[k], o);
            const char* nm = n > 0 && o[0] ? VCALL(const char*, g_si, SI_ORIGINNAME, int)(g_si, o[0]) : NULL;
            if (nm && nm[0]) {
                // "Partial Pull of L2" is a mouthful for a prompt.
                const char* of = strstr(nm, "Pull of ");
                if (of) snprintf(out, len, "%s Trigger", of + 8);
                else lstrcpynA(out, nm, len);
                *btn = XboxButton(VCALL(int, g_si, SI_TRANSLATE, int, int)(g_si, 2 /* Xbox 360 */, o[0]));
                return;
            }
        }
    static const char* xn[B_COUNT] = { "A Button", "B Button", "X Button", "Y Button", "Left Bumper", "Right Bumper",
        "Left Trigger", "Right Trigger", "Back Button", "Start Button", "Left Stick", "Right Stick",
        "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right" };
    for (int i = 0; i < 4; i++) if (g_xiOn[i]) {
        for (int b = 0; b < B_COUNT; b++) if (g_map[b] & (1u << action)) { lstrcpynA(out, xn[b], len); *btn = b; return; }
        return;
    }
}

static void NamesRestore() {
    uint32_t base = GameBase(), cur = 0;
    if (!g_textObj || !base) return;
    g_mem->Write(base + RVA_TOKEN_MAP, kTokenMap, N_TOKENS);
    if (R4(base + RVA_TEXT_INDEX, &cur) && cur == g_textObj) {       // else the game has dropped it
        for (int i = 0; i < N_TK; i++)
            if (g_entry[i] && R4(g_entry[i], &cur) && cur == g_newOfs[i]) W4(g_entry[i], g_oldOfs[i]);
        W4(g_textObj + TI_MODE, 0xFFFFFFFFu);
    }
    g_textObj = 0;
}

static void NamesTick() {
    if (!g_mem) return;
    bool icons = IconsTick();
    if (!S.prompts) { NamesRestore(); g_nameWhy = "off"; return; }
    DWORD now = GetTickCount();
    static bool hadIcons;
    if (now - g_nameAt < 1000 && icons == hadIcons) return;
    hadIcons = icons;
    g_nameAt = now;
    uint32_t base = GameBase();
    if (!base) { g_nameWhy = "not on this build of the game"; return; }
    uint32_t mapAt = base + RVA_TOKEN_MAP, obj = 0, n = 0, table = 0, chars = 0;
    if (!R4(base + RVA_TEXT_INDEX, &obj) || !obj || !R4(obj + TI_COUNT, &n) || !R4(obj + TI_TABLE, &table) ||
        !R4(obj + TI_CHARS, &chars) || !n || n > 20000 || !table || chars != table + n * 8) {
        g_textObj = 0; g_nameWhy = "waiting for the game's text"; return;
    }
    char want[N_TK][48];
    const wchar_t* pic[N_TK];
    bool any = false, same = obj == g_textObj;
    for (int i = 0; i < N_TK; i++) {
        int btn = kTokens[i].btn;
        if (kTokens[i].action >= 0) ButtonName(kTokens[i].action, want[i], sizeof(want[i]), &btn);
        else want[i][0] = 0;
        pic[i] = icons ? IconText(btn) : NULL;
        any = any || want[i][0];
    }
    if (!any) { NamesRestore(); g_nameWhy = "no controller, showing keys"; return; }
    for (int i = 0; i < N_TK; i++) {
        if (kTokens[i].fixed) lstrcpynA(want[i], kTokens[i].fixed, sizeof(want[i]));
        if (strcmp(want[i], g_nameNow[i]) || pic[i] != g_iconNow[i]) same = false;
    }
    if (same) return;
    NamesRestore();                                          // back to the game's own, then change
    signed char map[N_TOKENS];
    if (g_mem->Read(mapAt, map, N_TOKENS) != SWSE_OK || memcmp(map, kTokenMap, N_TOKENS)) {
        g_nameWhy = "the game's table is not as expected"; return;
    }
    // Find every entry before changing the first one.
    for (int i = 0; i < N_TK; i++) {
        uint32_t h = TextHash(kTokens[i].key), lo = 0, hi = n, v = 0;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            if (!R4(table + mid * 8, &v)) return;
            if (v < h) lo = mid + 1; else hi = mid;
        }
        g_entry[i] = 0;
        if (lo < n && R4(table + lo * 8, &v) && v == h && R4(table + lo * 8 + 4, &g_oldOfs[i])) g_entry[i] = table + lo * 8 + 4;
        else { g_nameWhy = "a text is missing in this language file"; return; }
    }
    // The pictures our icons sit on are the other languages' own signs.
    wchar_t jump[20] = L"";
    if (g_mem->Read(chars + g_oldOfs[0] * 2, jump, 38) != SWSE_OK || memcmp(jump, L"<H0>Jump Button</H>", 38)) {
        g_english = false;
        for (int i = 0; i < N_TK; i++) pic[i] = NULL;
    }
    g_textObj = obj;
    for (int i = 0; i < N_TK; i++) {
        lstrcpynA(g_nameNow[i], want[i], sizeof(g_nameNow[i]));
        g_iconNow[i] = pic[i];
        if (!want[i][0]) continue;                           // no button: keep showing the key
        wchar_t w[48] = L"";
        MultiByteToWideChar(CP_UTF8, 0, want[i], -1, w, 47);
        for (wchar_t* c = w; *c; c++) if (*c == L'<') *c = L' ';     // < starts the game's markup
        lstrcpyW(g_name[i], L"<H0>"); lstrcatW(g_name[i], w); lstrcatW(g_name[i], L"</H>");
        if (pic[i]) lstrcpyW(g_name[i], pic[i]);
        g_newOfs[i] = ((uint32_t)(uintptr_t)g_name[i] - chars) >> 1;
        W4(g_entry[i], g_newOfs[i]);
        map[kTokens[i].token] = -1;
    }
    g_mem->Write(mapAt, map, N_TOKENS);
    W4(obj + TI_MODE, 0xFFFFFFFFu);
    g_nameWhy = "controller names";
    SWSE_Logf(g_log, g_self, SWSE_LOG_INFO, "button names set: jump = %s, fire = %s / %s", g_nameNow[0], g_nameNow[9], g_nameNow[10]);
}

// ---- vibration ----------------------------------------------------------------
// The game still mixes its Xbox rumble every frame - weapon kicks, explosions,
// landings - into two motor strengths for pad 1, which on the PC is always
// "connected": the keyboard plays it. The PC version just never sends them to a
// controller. We do. A jolt when Stranger loses health is ours, on top.
#define RVA_PAD1         0x63CBC8u       // int: 9999 when pad 1 is played by the keyboard
#define RVA_MOTORS       0x63CC1Eu       // two words: the big left motor, the small right one
#define PAD_BY_KEYBOARD  9999
#define STUCK_MS         1500            // pausing the game freezes the mixer at its last values

static float g_lastHp = -1, g_jolt;
static uint32_t g_hpEpoch, g_motorLast;
static DWORD g_joltEnd, g_testBuzzEnd, g_motorAt, g_sentAt;
static bool  g_rumbling;
static WORD  g_sentL, g_sentR;
static float g_motorPeak;                // the strongest the game asked for, for `pad`
static const char* g_rumbleWhy = "no level yet";

static DWORD g_tickEnd; static bool g_tickBig;   // a short tick: gyro switched

static void Rumble(WORD l, WORD r) {
    if (g_xiSet) for (int i = 0; i < 4; i++) if (g_xiOn[i]) { XiVib v = { l, r }; g_xiSet(i, &v); }
    if (g_si) for (int i = 0; i < g_siPadN; i++)
        VCALL(void, g_si, SI_VIBRATE, u64, unsigned short, unsigned short)(g_si, g_siPads[i], l, r);
    g_rumbling = l || r; g_sentL = l; g_sentR = r; g_sentAt = GetTickCount();
}
static void GameMotors(DWORD now, float* l, float* r) {
    uint32_t base = GameBase(), pad = 0, m = 0;
    if (!base) { g_rumbleWhy = "hits only (not on this build of the game)"; return; }
    if (!R4(base + RVA_PAD1, &pad) || pad != PAD_BY_KEYBOARD || !R4(base + RVA_MOTORS, &m)) { g_rumbleWhy = "hits only (the game's pad 1 is off)"; return; }
    g_rumbleWhy = "the game's own";
    if (m != g_motorLast) { g_motorLast = m; g_motorAt = now; }
    if (!m || now - g_motorAt > STUCK_MS || Paused()) return;
    *l = (m & 0xFFFF) / 65535.0f; *r = (m >> 16) / 65535.0f;
    float most = *l > *r ? *l : *r;
    if (most > g_motorPeak) g_motorPeak = most;
}
static void RumbleTick(const SWSEFrameInfo* f, bool live) {
    DWORD now = GetTickCount();
    float l = 0, r = 0, hp = 0, mx = 0;
    if (f->levelUp) GameMotors(now, &l, &r);
    if (!g_game || !f->levelUp || g_game->PlayerHealth(&hp, &mx) != SWSE_OK || !(mx > 0)) g_lastHp = -1;
    else {
        if (g_hpEpoch != f->levelEpoch) { g_hpEpoch = f->levelEpoch; g_lastHp = -1; }
        float lost = g_lastHp >= 0 ? (g_lastHp - hp) / mx : 0;
        g_lastHp = hp;
        if (live && lost >= 0.01f) {
            g_jolt = 0.35f + lost * 3;
            if (g_jolt > 1) g_jolt = 1;
            g_joltEnd = now + 150 + (DWORD)(300 * g_jolt);
        }
    }
    if (g_jolt > 0) {
        if ((LONG)(now - g_joltEnd) >= 0) g_jolt = 0;
        if (g_jolt > l) l = g_jolt;
        if (g_jolt * 0.6f > r) r = g_jolt * 0.6f;
    }
    if (g_tickEnd) {                     // big motor = on, small motor = off
        if ((LONG)(now - g_tickEnd) >= 0) g_tickEnd = 0;
        else if (g_tickBig) l = 1; else r = 0.6f;
    }
    if (!live) l = r = 0;
    l *= S.rumble; r *= S.rumble;
    if (g_testBuzzEnd) {                 // `pad rumble`: with the console open, so not "live"
        if ((LONG)(now - g_testBuzzEnd) >= 0) g_testBuzzEnd = 0;
        else if (g_testBuzzEnd - now > 500) l = 1; else r = 1;
    }
    WORD wl = (WORD)(65535 * l), wr = (WORD)(65535 * r);
    // Steam lets a vibration run out, so one that goes on is sent again now and then.
    if (wl != g_sentL || wr != g_sentR || ((wl || wr) && now - g_sentAt >= 100)) Rumble(wl, wr);
}

// ---------------------------------------------------------------------------
//  per frame, commands, switch
// ---------------------------------------------------------------------------
static DWORD    g_testEnd;
static unsigned g_testLast;
static bool     g_testing;

static void ActionNames(unsigned bits, char* out, int len) {
    int n = 0; out[0] = 0;
    for (int a = 0; a < A_COUNT && n < len - 16; a++)
        if (bits & (1u << a)) n += snprintf(out + n, len - n, "%s%s", n ? ", " : "", kActions[a].name);
}

static bool g_gyroSeen;

// Gyro off and on: its own action, or the right stick clicked while LB is held.
// That click must not switch the view as well, and not once LB is let go either.
static void GyroToggle(PadState* st, bool live) {
    static bool was, chord;
    const unsigned view = 1u << A_CAMERA;
    if (!(st->actions & view)) chord = false;
    else if (!was && (st->actions & (1u << A_FINE)) && S.gyroAim != GYRO_OFF && g_siPadN > 0) chord = true;
    bool now = chord || (st->actions & (1u << A_GYROTOGGLE));
    if (chord) st->actions &= ~view;
    static bool down;
    if (now && !down && live && S.gyroAim != GYRO_OFF) {
        g_gyroOut = !g_gyroOut;
        g_tickBig = !g_gyroOut;
        g_tickEnd = GetTickCount() + (g_tickBig ? 140 : 90);
    }
    down = now;
    was = (st->actions & view) || chord;
}

static void SWSE_CALL OnTick(const SWSEFrameInfo* f, void*) {
    PadState st; memset(&st, 0, sizeof(st));
    unsigned raw = 0;
    if (S.xinput) XiRead(&st, &raw);
    if (S.steam) SiRead(&st);
    NamesTick();
    if (st.yaw != 0 || st.pitch != 0) g_gyroSeen = true;

    if (g_testing) {
        unsigned sig = st.actions ^ (raw << 5);
        if (sig != g_testLast) {
            g_testLast = sig;
            char names[300], b[100] = ""; int n = 0;
            ActionNames(st.actions, names, sizeof(names));
            for (int k = 0; k < B_COUNT; k++) if (raw & (1u << k)) n += snprintf(b + n, sizeof(b) - n, "%s ", kBtns[k].name);
            SWSE_Printf(g_con, g_self, "pad: %s-> %s", b, names[0] ? names : "(nothing)");
        }
        // And the gyro, to check that left is left: says so once per swing.
        static int swing;
        int s = st.yaw > 40 ? 1 : st.yaw < -40 ? 2 : st.pitch > 40 ? 3 : st.pitch < -40 ? 4 : 0;
        if (s && s != swing) SWSE_Printf(g_con, g_self, "pad: gyro turns %s", s == 1 ? "right" : s == 2 ? "left" : s == 3 ? "up" : "down");
        if (s) swing = s;
        if ((LONG)(GetTickCount() - g_testEnd) >= 0) { g_testing = false; SWSE_Printf(g_con, g_self, "pad: test over"); }
    }

    // SendInput goes to whatever window has the keyboard: only ever the game's.
    bool live = !f->consoleOpen && (!g_game || g_game->InputFocused());
    GyroToggle(&st, live);
    if (live) Play(st, f->dtMs, !g_live);
    else if (g_live) ReleaseAll();
    g_live = live;
    RumbleTick(f, live);
}

// With a pad profile picked in the launcher the game's own pad code runs too,
// and every button would act twice - with the trigger bug.
static bool WrongProfile() { return g_cfgSection[0] && g_cfgActive[0] && lstrcmpiA(g_cfgActive, g_cfgSection) != 0; }
static void WarnProfile() {
    if (WrongProfile())
        SWSE_Printf(g_con, g_self, "pad: WARNING - the launcher is set to \"%s\". Pick \"%s\" there, or the game's own pad code runs as well",
                    g_cfgActive, g_cfgSection);
}

static void Status() {
    int xi = 0;
    for (int i = 0; i < 4; i++) xi += g_xiOn[i];
    SWSE_Printf(g_con, g_self, "XInput: %s, %d pad(s) (%s)", S.xinput ? "on" : "off", xi, g_xiDll);
    SWSE_Printf(g_con, g_self, "Steam Input: %s - %s, %d controller(s), actions %s", S.steam ? "on" : "off",
                g_siWhy, g_siPadN, g_siSet ? "loaded" : "not loaded");
    if (g_cfgSection[0]) SWSE_Printf(g_con, g_self, "keys: from config.txt, section \"%s\"", g_cfgSection);
    else SWSE_Printf(g_con, g_self, "keys: NO keyboard section found in config.txt - only the few known defaults work");
    SWSE_Printf(g_con, g_self, "movement: %s", g_moveWhy);
    SWSE_Printf(g_con, g_self, "prompts: %s; icons: %s", g_nameWhy, g_iconWhy);
    if (g_textObj) SWSE_Printf(g_con, g_self, "  jump = %s, capture = %s, fire = %s / %s, punch = %s", g_nameNow[0], g_nameNow[2],
                               g_nameNow[9], g_nameNow[10], g_nameNow[16]);
    WarnProfile();
    char miss[300] = ""; int n = 0;
    for (int a = 0; a < A_FINE; a++) if (!g_key[a] && n < (int)sizeof(miss) - 60)
        n += snprintf(miss + n, sizeof(miss) - n, " %s%s%s%s", kActions[a].name,
                      g_keyText[a][0] ? "(" : "", g_keyText[a], g_keyText[a][0] ? "?)" : "");
    if (n) SWSE_Printf(g_con, g_self, "no key for:%s - set key.<action> in gamepad.txt", miss);
    if (g_motorPeak > 0) SWSE_Printf(g_con, g_self, "vibration: %s, strongest so far %.0f%%", g_rumbleWhy, g_motorPeak * 100);
    else SWSE_Printf(g_con, g_self, "vibration: %s%s", g_rumbleWhy, g_rumbleWhy[0] == 't' ? ", nothing felt yet" : "");
    SWSE_Printf(g_con, g_self, "gyro: gyro_aim = %s%s, speed %.1f, %s; view: %s", kGyro[S.gyroAim], g_gyroOut ? " (switched off: LB + right stick click)" : "", S.gyro,
                g_gyroSeen ? "moving" : g_siPadN ? "no motion seen from the controller yet" : "needs Steam Input", FirstPerson() ? "first person" : "third person");
    SWSE_Printf(g_con, g_self, "camera: look_speed %.0f, sens_x %.2f, sens_y %.2f, curve %.1f", S.speed, S.sensX, S.sensY, S.curve);
}

static void SWSE_CALL Cmd_Pad(int32_t argc, const char* const* argv, void*) {
    const char* c = argc > 1 ? argv[1] : "";
    if (!*c) { Status(); return; }
    if (!lstrcmpiA(c, "reload")) {
        ReleaseAll(); LoadAll();
        if (!S.steam) SiStop();
        g_siTries = 0;
        Status();
    } else if (!lstrcmpiA(c, "sens") && argc > 2) {
        char k[] = "look_speed", v[32]; lstrcpynA(v, argv[2], sizeof(v));
        ApplySetting(k, v);
        SWSE_Printf(g_con, g_self, "pad: look_speed = %.0f for this session - put it in gamepad.txt to keep it", S.speed);
    } else if (!lstrcmpiA(c, "gyro") && argc > 2) {
        char k[] = "gyro_speed", ka[] = "gyro_aim", v[32]; lstrcpynA(v, argv[2], sizeof(v));
        ApplySetting(atof(v) > 0 ? k : ka, v);
        g_gyroOut = false;
        SWSE_Printf(g_con, g_self, "pad: gyro_aim = %s, gyro_speed = %.1f for this session - gamepad.txt keeps it", kGyro[S.gyroAim], S.gyro);
    } else if (!lstrcmpiA(c, "icons") && argc > 2) {
        char k[] = "icon_style", v[32]; lstrcpynA(v, argv[2], sizeof(v));
        ApplySetting(k, v);
        SWSE_Printf(g_con, g_self, "pad: icon_style = %s for this session - gamepad.txt keeps it", kStyle[S.style]);
    } else if (!lstrcmpiA(c, "rumble")) {
        g_testBuzzEnd = GetTickCount() + 1000;
        SWSE_Printf(g_con, g_self, "pad: half a second on the big motor, then half a second on the small one");
    } else if (!lstrcmpiA(c, "test")) {
        g_testing = true; g_testLast = 0; g_testEnd = GetTickCount() + 15000;
        SWSE_Printf(g_con, g_self, "pad: press buttons and swing the controller for 15 seconds");
    } else if (!lstrcmpiA(c, "keys")) {
        for (int a = 0; a < A_FINE; a++)
            SWSE_Printf(g_con, g_self, "  %-12s %s%s", kActions[a].name, g_keyText[a][0] ? g_keyText[a] : "-",
                        g_keyText[a][0] && !g_key[a] ? "  (key name not understood)" : "");
    } else if (!lstrcmpiA(c, "steam")) {
        bool ok = g_si && g_siPadN > 0 && VCALL(bool, g_si, SI_PANEL, u64)(g_si, g_siPads[0]);
        SWSE_Printf(g_con, g_self, ok ? "pad: Steam's layout screen opened" : "pad: Steam could not open its layout screen (%s)", g_siWhy);
    } else SWSE_Printf(g_con, g_self, "pad | pad test | pad rumble | pad gyro <speed, or off/first/always/hold> | pad icons <xbox/playstation/steam/auto> | pad sens <speed> | pad keys | pad steam | pad reload");
}

static void SWSE_CALL OnReload(uint32_t, const void*, void*) { ReleaseAll(); LoadAll(); }

static int32_t SWSE_CALL OnEnable(char* msg, int32_t len, void*) {
    LoadAll();
    ArtLoad();
    g_scan = true;
    WarnProfile();
    XiLoad();
    g_siTries = 0; g_live = false; g_lastHp = -1; g_jolt = 0; g_motorPeak = 0; g_testBuzzEnd = 0; g_gyroOut = false; g_tickEnd = 0;
    SWSE_Msg(msg, len, "gamepad on - `pad` shows what it found, `pad test` checks the buttons");
    return 1;
}
static int32_t SWSE_CALL OnDisable(char* msg, int32_t len, void*) {
    ReleaseAll();
    if (g_rumbling) Rumble(0, 0);
    if (g_mem) { NamesRestore(); IconsOff(); }
    SiStop();
    SWSE_Msg(msg, len, "gamepad off");
    return 1;
}

#define PAD_VERSION SWSE_MAKE_VERSION(0, 8, 0, 0)

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Query(const SWSEInterface*, SWSEPluginInfo* info) {
    info->apiVersion     = SWSE_PLUGIN_API_VERSION;
    info->name           = "gamepad";
    info->version        = PAD_VERSION;
    info->minSwseVersion = SWSE_MAKE_VERSION(1, 1, 0, 0);
    info->description    = "controller support: Steam Input actions and XInput, with separate triggers";
    info->aliases        = "controller";
    return 1;
}

SWSE_PLUGIN_EXPORT int32_t SWSE_CALL SWSEPlugin_Load(const SWSEInterface* swse) {
    g_self = swse->self;
    g_log  = SWSE_GET(swse, SWSELogAPI,     SWSE_IFACE_LOG,     1);
    g_con  = SWSE_GET(swse, SWSEConsoleAPI, SWSE_IFACE_CONSOLE, 1);
    g_game = SWSE_GET(swse, SWSEGameAPI,    SWSE_IFACE_GAME,    1);
    g_mods = SWSE_GET(swse, SWSEModsAPI,    SWSE_IFACE_MODS,    1);
    g_mem  = SWSE_GET(swse, SWSEMemoryAPI,  SWSE_IFACE_MEMORY,  1);   // optional: button names
    const SWSEFrameAPI*    frame = SWSE_GET(swse, SWSEFrameAPI,    SWSE_IFACE_FRAME,    1);
    const SWSEEventsAPI*   ev    = SWSE_GET(swse, SWSEEventsAPI,   SWSE_IFACE_EVENTS,   1);
    const SWSEFeaturesAPI* feat  = SWSE_GET(swse, SWSEFeaturesAPI, SWSE_IFACE_FEATURES, 1);
    if (!g_log || !g_con || !g_game || !g_mods || !frame || !ev || !feat) return 0;

    SWSECommandDesc cmd; memset(&cmd, 0, sizeof(cmd));
    cmd.size = sizeof(cmd);
    cmd.name = "pad";
    cmd.help = "pad [test | rumble | gyro <speed> | icons <style> | sens <speed> | keys | steam | reload] - the controller plugin";
    cmd.fn   = Cmd_Pad;
    if (g_con->RegisterCommand(g_self, &cmd) != SWSE_OK) return 0;
    if (frame->Register(g_self, SWSE_FRAME_TICK, OnTick, NULL) != SWSE_OK) return 0;
    g_glapi = SWSE_GET(swse, SWSEGLAPI, SWSE_IFACE_GL, 1);            // optional: button icons
    if (g_glapi && ev->Subscribe(g_self, SWSE_EV_TEXTURE_UPLOAD, OnUpload, NULL) != SWSE_OK) g_glapi = NULL;
    ev->Subscribe(g_self, SWSE_EV_MODS_RELOADED, OnReload, NULL);
    return feat->SetHandlers(g_self, OnEnable, OnDisable, NULL) == SWSE_OK;
}

// Quitting with a button held would leave its key down for the whole desktop.
// SWSE raises no "game exits" event, so this is the last chance to let go;
// SendInput is a plain system call and takes no loader lock.
BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_DETACH) ReleaseKeys();
    return TRUE;
}
