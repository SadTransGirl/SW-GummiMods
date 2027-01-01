// Puts the repair into the text of a character's vertex program. See bonefix.cpp.
//
// The game unpacks a bone's first row like this, once for each of two bones:
//     FRC R0.x, c[A0.x + 8].y;            or   FRC R0.y, c[A0.x + 8];
//     MAD R1.y, R0.x, 4, -2;
// Behind each FRC goes a block that works out whether y went round, and if so adds
// or takes off the 1 that puts it right (4 after the game's own MAD).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define BONE_MARK "bonek"

// A line "FRC Rn.c, c[A0.x + k].y;" or "FRC Rn.y, c[A0.x + k];" (ARB), or the same as
// "FRC.F Rn.c, c[Rm.w + k]..." (NVIDIA's own format, what a GeForce gets): its register,
// what the row is looked up with, and k.
static bool BoneLine(const char* l, const char* e, char* reg, char* idx, int* k) {
    char buf[96], ix[16]; int r, n = 0; char c; size_t len = e - l;
    if (len >= sizeof(buf) || len < 20 || memcmp(l, "FRC", 3)) return false;
    memcpy(buf, l, len); buf[len] = 0;
    while (len && (buf[len - 1] == '\r' || buf[len - 1] == ' ')) buf[--len] = 0;
    const char* s = buf + 3; if (!memcmp(s, ".F", 2)) s += 2;
    *k = 0;
    if (sscanf(s, " R%d.%c, c[%15[A-Z0-9.x-w] + %d]%n", &r, &c, ix, k, &n) != 4 || !n) return false;
    const char* rest = s + n;
    if (strcmp(rest, ".y;") && !(c == 'y' && !strcmp(rest, ";"))) return false;
    if (!strchr("xyzw", c) || r > 99 || r < 0 || !strchr(ix, '.')) return false;
    sprintf(reg, "R%d.%c", r, c); strcpy(idx, ix);
    return true;
}
// The repaired text, malloc'ed, or NULL: not a character's program, or already done.
static char* FixBones(const char* t, int len, int* out) {
    const char* stop = t + len; int found = 0, k; char reg[16], idx[16];
    bool nv = len > 12 && !memcmp(t, "!!NVvp5.0", 9);
    if (len < 12 || (!nv && memcmp(t, "!!ARBvp1.0", 10))) return NULL;
    for (const char* l = t; l < stop; ) {
        const char* e = (const char*)memchr(l, '\n', stop - l); if (!e) e = stop;
        if (e - l > 5 && !memcmp(l, "FRC", 3)) { if (!BoneLine(l, e, reg, idx, &k)) return NULL; found++; }
        for (const char* p = l; p + 5 <= e; p++) if (!memcmp(p, BONE_MARK, 5)) return NULL;
        l = e + 1;
    }
    if (found != 2) return NULL;
    char* o = (char*)malloc(len + 4096); if (!o) return NULL;
    int n = 0; bool head = false;
    for (const char* l = t; l < stop; ) {
        const char* e = (const char*)memchr(l, '\n', stop - l); e = e ? e + 1 : stop;
        memcpy(o + n, l, e - l); n += (int)(e - l);
        // ARB: declarations right after the first line, unless options follow. NVIDIA: after its own TEMP line.
        if (!head && (nv ? !memcmp(l, "TEMP ", 5) : (e >= stop || memcmp(e, "OPTION", 6)))) {
            head = true;
            n += sprintf(o + n, "PARAM bonek = { 0.0009765625, 2.0, 4.0, 0.5 };\nPARAM bonej = { 1.0, -1.0, 0.0, 0.0 };\n"
                                "TEMP boneA;\nTEMP boneB;\nTEMP boneC;\n");
        } else if (head) {
            const char* x = e; while (x > l && (x[-1] == '\n' || x[-1] == '\r')) x--;
            if (BoneLine(l, x, reg, idx, &k)) n += sprintf(o + n,
                "MOV boneA, c[%s + %d];\n"
                "MOV boneB, c[%s + %d];\n"
                "ADD boneC.x, boneA.y, bonek.w;\n"
                "FLR boneC.x, boneC.x;\n"
                "MAD boneA.x, boneC.x, bonek.x, -bonek.y;\n"              // x, as the game unpacks it
                "MAD boneC.x, %s, bonek.z, -bonek.y;\n"                   // y, as the game unpacks it
                "SLT boneC.w, boneC.x, bonej.z;\n"
                "MAD boneC.w, boneC.w, bonek.y, bonej.y;\n"               // +1 where y < 0, else -1: the way back
                "MAD boneC.y, boneC.w, bonek.z, boneC.x;\n"               // the other y it could be
                "MUL boneA.w, boneA.x, boneA.x;\n"
                "MAD boneA.w, boneA.z, boneA.z, boneA.w;\n"               // x2 + z2
                "DP3 boneB.w, boneB, boneB;\n"
                "ADD boneA.w, boneB.w, -boneA.w;\n"                       // so y2 should be this: the rows are as long as each other
                "MUL boneB.x, boneA.x, boneB.x;\n"
                "MAD boneB.x, boneA.z, boneB.z, boneB.x;\n"               // and y * b.y the opposite of this: they stand square
                "MAD boneA.xy, boneC, boneC, -boneA.w;\n"
                "MAD boneB.xy, boneC, boneB.y, boneB.x;\n"
                "MUL boneA.xy, boneA, boneA;\n"
                "MUL boneB.xy, boneB, boneB;\n"
                "MAD boneA.xy, boneB, bonek.z, boneA;\n"                  // how badly each y fits
                "SLT boneA.x, boneA.y, boneA.x;\n"
                "MAD %s, boneA.x, boneC.w, %s;\n", idx, k, idx, k + 1, reg, reg, reg);
        }
        l = e;
    }
    o[n] = 0; *out = n; return o;
}
