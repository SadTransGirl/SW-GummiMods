// rework.h - what the plugin does with a program text that SWSE hands to the driver.
#ifndef REWORK_H
#define REWORK_H
#include <stdlib.h>
#include "swayinject.h"

static const char kMark[] = "# swsew: left as the game made it\n";
static bool Has(const char* a, const char* end, const char* word) {
    size_t n = strlen(word);
    for (; a + n <= end; a++) if (!memcmp(a, word, n)) return true;
    return false;
}
// 0: not a text SWSE added sway to - pass it on untouched.
// 1: *out is the program swaying where it should. 2: *out is the game's own program, with a remark
//    (SWSE looks for the word every two seconds, and without it does all its programs over again).
// *out is malloc'ed. Every line SWSE adds holds "swse", and none of the game's do: taking those lines
// out gives the game's own text back, letter for letter.
static int Rework(const char* t, int len, char** out, int* outLen, int* why) {
    const char* stop = t + len;
    if (len < 12 || !Has(t, stop, "swsew")) return 0;
    char* own = (char*)malloc(len + 1); if (!own) return 0;
    int n = 0, up = 1; bool attribSeed = false;
    for (const char* l = t; l < stop; ) {
        const char* e = (const char*)memchr(l, '\n', stop - l); e = e ? e + 1 : stop;
        if (!Has(l, e, "swse")) { memcpy(own + n, l, e - l); n += (int)(e - l); }
        else if (e - l > 14 && !memcmp(l, "MAX swseT.w, ", 13)) {                 // SWSE's settings, read from its own lines: `wind axis`
            const char* dot = (const char*)memchr(l + 13, '.', e - l - 13);
            if (dot && dot[1] == 'y') up = 0;
        } else if (Has(l, e, "MAD swseT.x, vertex.attrib[1].w")) attribSeed = true;  // and `wind seed`
        l = e;
    }
    own[n] = 0;
    int max = n + 4096; char* res = (char*)malloc(max);
    if (!res) { free(own); return 0; }
    int k = SwayBuild(own, n, up, attribSeed, res, max, why, NULL);
    if (k) { free(own); *out = res; *outLen = k; return 1; }
    const char* first = (const char*)memchr(own, '\n', n); first = first ? first + 1 : own + n;
    k = (int)(first - own);
    memcpy(res, own, k); memcpy(res + k, kMark, sizeof(kMark) - 1); k += sizeof(kMark) - 1;
    memcpy(res + k, first, own + n - first); k += (int)(own + n - first); res[k] = 0;
    free(own); *out = res; *outLen = k;
    return 2;
}
#endif
