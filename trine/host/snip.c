/* CuttleSearch: the snippet program's host side (snip.h). The program does the work; this file puts
 * the text and the phrases where it reads them and hands back what it wrote. */
#include "snip.h"
#include "memhost.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OBJ_MAX 65534u                      /* Trine's largest object; every array below is 16-bit numbers in one */
#define TOK_MAX (SNIP_TEXT_MAX / 2 + 1)     /* a token is at least a byte, and so is what parts two of them */
#define HIT_MAX (OBJ_MAX / 2)               /* (token, query token) pairs a text may have */
#define P_MAX 65528u                        /* the phrases' object, in bytes */
#define SEEN_MAX 1024                       /* phrases (query.c's MAX_PHRASES) */

enum { W_TEXT, W_LEN, W_P, W_OUT, W_STARTS, W_HITP, W_HITCAP, W_INSTO, W_FIRSTS, W_SEEN, W_FB, W_TOKENS, W_TOKCAP = 16,
       W_ENDS = 18, W_HITJ, W_INSTP, W_PAIRS, W_TRI, W_WORDS };
#define PAIR_BYTES 8192u                    /* A bit for each pair of a token's first two bytes */
#define TRI_BYTES 4096u                     /* A bit for each three first bytes, five bits of each */
#ifndef SNIP_Y
#define SNIP_Y 1                            /* 0: a control (the y pair left out) */
#endif

struct Snip {
    TrineImage *img; TrineJit *jit; TrineVM *vm;
    int64_t w, ref[W_WORDS];
    int have;                               /* phrases were given */
    uint64_t calls, steps, bytes, tokens;   /* since it was opened */
};

static void *at(Snip *s, int64_t ref)
{
    void *p; uint32_t n;
    return trine_host_get(s->vm, ref, &p, &n) ? NULL : p;
}

Snip *snip_open(Prog snip, int jit, char *err, size_t errn)
{
    static const uint32_t size[W_WORDS] = {
        [W_TEXT] = SNIP_TEXT_MAX + 8, [W_P] = P_MAX, [W_OUT] = OBJ_MAX, [W_STARTS] = TOK_MAX * 2,
        [W_ENDS] = TOK_MAX * 2,
        [W_HITP] = HIT_MAX * 2, [W_HITJ] = HIT_MAX * 2, [W_INSTO] = HIT_MAX * 2, [W_INSTP] = HIT_MAX * 2,
        [W_FIRSTS] = TOK_MAX * 2, [W_SEEN] = SEEN_MAX * 8, [W_FB] = 256,
        [W_PAIRS] = PAIR_BYTES, [W_TRI] = TRI_BYTES };
    Snip *s = calloc(1, sizeof *s);
    if (!s) { snprintf(err, errn, "out of host memory"); return NULL; }
    if (prog_open(snip.b, snip.n, jit, &s->img, &s->jit, err, errn) ||
        trine_vm_new(&s->vm, s->img, NULL, s->jit, NULL)) {
        if (!*err) snprintf(err, errn, "cannot open the snippet VM");
        snip_close(s);
        return NULL;
    }
    int bad = trine_host_put(s->vm, NULL, W_WORDS * 8, &s->w);
    for (int i = 0; i < W_WORDS && !bad; i++)
        if (size[i]) bad = trine_host_put(s->vm, NULL, size[i], &s->ref[i]);
    int64_t *w = bad ? NULL : at(s, s->w);
    if (!w) { snprintf(err, errn, "guest memory is full"); snip_close(s); return NULL; }
    memset(w, 0, W_WORDS * 8);
    for (int i = 0; i < W_WORDS; i++) if (size[i]) w[i] = s->ref[i];
    w[W_HITCAP] = HIT_MAX; w[W_TOKCAP] = TOK_MAX;
    return s;
}

static int tri_ctl;                         /* controls: 1 no table given, 2 a stem of three marks one bit */
void snip_tri_control(int how) { tri_ctl = how; }

int snip_phrases(Snip *s, char **tok, const long *nt, const int *pre, long np, char *err, size_t errn)
{
    size_t q = 0, bytes = 0;
    for (long i = 0; i < np; i++) q += (size_t)nt[i];
    for (size_t j = 0; j < q; j++) bytes += strlen(tok[j]);
    size_t head = (2 + (size_t)np + 4 * q) * 8;
    int64_t *p = at(s, s->ref[W_P]);
    uint8_t *fb = at(s, s->ref[W_FB]), *pr = at(s, s->ref[W_PAIRS]), *tr = at(s, s->ref[W_TRI]);
    if (np > SEEN_MAX || head + bytes > P_MAX || !p || !fb || !pr || !tr) {
        snprintf(err, errn, "query too large for a snippet");
        return -1;
    }
    p[0] = (int64_t)q; p[1] = np;
    memset(fb, 0, 256);
    memset(pr, 0, PAIR_BYTES);
    memset(tr, 0, TRI_BYTES);
    size_t j = 0, off = head;
    for (long i = 0; i < np; i++) {
        p[2 + i] = nt[i];
        for (long t = 0; t < nt[i]; t++, j++) {
            size_t len = strlen(tok[j]);
            int64_t *e = p + 2 + np + 4 * j;
            e[0] = (int64_t)off; e[1] = (int64_t)len; e[2] = (t == 0) | (pre[i] && t == nt[i] - 1 ? 2 : 0); e[3] = i;
            memcpy((uint8_t *)p + off, tok[j], len);
            off += len;
            if (!len) {                                             /* no first byte */
                memset(fb, 1, 256); memset(pr, 0xff, PAIR_BYTES); memset(tr, 0xff, TRI_BYTES);
                continue;
            }
            uint8_t a = (uint8_t)tok[j][0], b = (uint8_t)tok[j][1];
            fb[a] = 1;
            /* A stem of two bytes or more keeps its token's second byte, but for y turned to i in a stem
             * of exactly two; a stem of one byte may come of any token that begins with it. */
            if (len == 1) memset(pr + a * 32u, 0xff, 32);
            else {
                pr[a * 32u + (b >> 3)] |= (uint8_t)(1u << (b & 7));
                if (SNIP_Y && len == 2 && b == 'i') pr[a * 32u + ('y' >> 3)] |= (uint8_t)(1u << ('y' & 7));
            }
            /* A stem of four bytes or more keeps its token's third byte; a shorter one may come of any
             * third byte. The low five bits of each byte: 128 bytes of bits a first byte, 4 a pair. */
            uint8_t *t1 = tr + (a & 31u) * 128u;
            if (len == 1) memset(t1, 0xff, 128);
            else if (len < (tri_ctl == 2 ? 3u : 4u)) {
                memset(t1 + (b & 31u) * 4u, 0xff, 4);
                if (SNIP_Y && len == 2 && b == 'i') memset(t1 + ('y' & 31u) * 4u, 0xff, 4);
            } else {
                uint8_t c = (uint8_t)tok[j][2];
                t1[(b & 31u) * 4u + ((c & 31u) >> 3)] |= (uint8_t)(1u << (c & 7));
            }
        }
    }
    s->have = 1;
    return 0;
}

static int no_zero;                         /* a control: a token byte after the text, not a zero */
void snip_no_zero(int on) { no_zero = on; }

long snip_run(Snip *s, const uint8_t *text, size_t n, const uint8_t **out, char *err, size_t errn)
{
    if (!s->have) { snprintf(err, errn, "no phrases: a P line comes first"); return -1; }
    if (n > SNIP_TEXT_MAX) {
        snprintf(err, errn, "the text is longer than a snippet takes (%u bytes)", SNIP_TEXT_MAX);
        return -1;
    }
    uint8_t *b = at(s, s->ref[W_TEXT]);
    int64_t *w = at(s, s->w);
    if (!b || !w) { snprintf(err, errn, "a reference went stale"); return -1; }
    memcpy(b, text, n);
    w[W_TRI] = tri_ctl == 1 ? 0 : s->ref[W_TRI];
    b[n] = no_zero ? 'a' : 0;               /* The scan's loop over a token's bytes stops at this zero */
    w[W_LEN] = (int64_t)n;
    trine_vm_set_reg(s->vm, 1, s->w);
    uint64_t before = trine_vm_steps(s->vm);
    int trap = trine_vm_call(s->vm, trine_image_entry(s->img), 0);
    if (trap != TRAP_NONE) {
        snprintf(err, errn, "snip: trap %s at pc %u", trine_trap_name(trap), trine_vm_pc(s->vm));
        return -1;
    }
    s->steps += trine_vm_steps(s->vm) - before; s->calls++; s->bytes += n; s->tokens += (uint64_t)w[W_TOKENS];
    long len = (long)trine_vm_reg(s->vm, 0);
    if (len < 0) {
        snprintf(err, errn, "a text matches the query in more places than a snippet takes");
        return -1;
    }
    *out = at(s, s->ref[W_OUT]);
    if (!*out) { snprintf(err, errn, "a reference went stale"); return -1; }
    return len;
}

void snip_stats(const Snip *s, uint64_t *calls, uint64_t *steps, uint64_t *bytes, uint64_t *tokens)
{
    *calls = s->calls; *steps = s->steps; *bytes = s->bytes; *tokens = s->tokens;
}

void snip_close(Snip *s)
{
    if (!s) return;
    trine_vm_free(s->vm); trine_jit_free(s->jit); trine_image_free(s->img);
    free(s);
}
