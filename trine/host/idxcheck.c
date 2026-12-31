/* CuttleSearch: see idxcheck.h. */
#include "idxcheck.h"
#include <string.h>

static uint64_t rd(const uint8_t *p, int n)
{
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static int cmpn(const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn)     /* brainidx.c's order */
{
    int c = memcmp(a, b, (size_t)(an < bn ? an : bn));
    return c ? c : (an > bn) - (an < bn);
}

int idx_check(const uint8_t *f, size_t il, const char **why)
{
    *why = NULL;
    if (il < 32 || memcmp(f, "BRAINIX1", 8)) { *why = "is not an index"; return -1; }
    uint64_t N = rd(f + 8, 4), NT = rd(f + 12, 4), NP = rd(f + 24, 8);
    size_t at = 32;
    if (N > (il - at) / 12) { *why = "holds fewer rows than it says"; return -1; }
    at += (size_t)N * 12;
    if (NT > (il - at) / 16) { *why = "holds fewer terms than it says"; return -1; }
    if (NP > il / 8) { *why = "holds fewer postings than it says"; return -1; }
    const uint8_t *prev = NULL;
    uint64_t prevn = 0;
    for (uint64_t i = 0; i < NT; i++) {
        if (il - at < 16) { *why = "ends inside its terms"; return -1; }
        uint64_t n = rd(f + at, 4);
        if (n > il - at - 16) { *why = "has a term that runs past its end"; return -1; }
        const uint8_t *s = f + at + 4;
        if (i && cmpn(prev, prevn, s, n) >= 0) { *why = "has its terms out of order"; return -1; }
        uint64_t first = rd(s + n, 8), count = rd(s + n + 8, 4);
        if (first > NP || count > NP - first) {
            *why = "has a term whose postings lie outside the postings";
            return -1;
        }
        at += 4 + (size_t)n + 12;
        prev = s; prevn = n;
    }
    if (il - at != NP * 8) { *why = "is not as long as its counts say"; return -1; }
    for (uint64_t j = 0; j < NP; j++) {
        uint64_t p = rd(f + at + 8 * (size_t)j, 8);
        if (p >> 32 >= N || (p >> 24 & 0xFF) >= 4) {
            *why = "has a posting that names a row or a column it does not hold";
            return -1;
        }
    }
    return 0;
}
