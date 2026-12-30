/* Copied 2026-12-11 from Trine's workhorse 6 (Trine/workhorse/brain/brainidx.c). Changed here since: idx_load
 * checks the index first and writes it a chunk at a time, the terms in one block. */
/* Workhorse 6: the brain's index in one guest's memory (brainidx.h; README.md, slices 1 and 4a). Public API only. */
#include "brainidx.h"
#include "idxcheck.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { POST = 2, LENS = 3, W = 4, STAMP = 5, SCORE = 6, QSTAMP = 7, CAND = 8, TOUCHED = 9, MARKS = 12, LISTS = 13 };

/* A fault ends the process, or, while this thread loads an index softly, goes back to who asked. */
static _Thread_local jmp_buf *soft;
static _Thread_local char soft_why[200];
void idx_soft(jmp_buf *back) { soft = back; }
const char *idx_why(void) { return soft_why; }
static void die(const char *m)
{
    if (soft) { snprintf(soft_why, sizeof soft_why, "%s", m); longjmp(*soft, 1); }
    fprintf(stderr, "brain: %s\n", m);
    exit(1);
}

static void *grow(void *p, uint32_t *cap, uint64_t need, size_t w)
{
    if (need <= *cap) return p;
    uint64_t c = *cap ? *cap : 64;
    while (c < need) c *= 2;
    if (c > 0xFFFFFFFFu) die("the batch is too large");
    p = realloc(p, (size_t)c * w);
    if (!p) die("out of host memory");
    *cap = (uint32_t)c;
    return p;
}

static uint64_t rd(const uint8_t *p, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i]; return v; }

static int64_t put(TrineVM *vm, const void *p, uint32_t n)
{
    int64_t ref;
    if (trine_host_put(vm, p, n, &ref)) die("guest memory is full");
    return ref;
}

static uint8_t *at(TrineVM *vm, int64_t ref)
{
    void *p; uint32_t n;
    if (trine_host_get(vm, ref, &p, &n)) die("a reference went stale");
    return p;
}

/* element i of the chunk vector in session word s; its chunk is allocated on first use */
static uint8_t *cell(Index *ix, int s, uint64_t i, uint32_t per, uint32_t w)
{
    uint64_t c = i / per;
    if (c >= NCH) die("the index outgrew one guest");
    int64_t *refs = (int64_t *)at(ix->vm, ix->S[s]);
    if (!refs[c]) {
        int64_t chunk = put(ix->vm, NULL, per * w);
        refs = (int64_t *)at(ix->vm, ix->S[s]);
        refs[c] = chunk;
    }
    return at(ix->vm, refs[c]) + (i % per) * w;
}

static void w64(Index *ix, int s, uint64_t i, int64_t v) { memcpy(cell(ix, s, i, PER64, 8), &v, 8); }
static int64_t r64(Index *ix, int s, uint64_t i) { int64_t v; memcpy(&v, cell(ix, s, i, PER64, 8), 8); return v; }
static void w32(Index *ix, int s, uint64_t i, uint32_t v) { memcpy(cell(ix, s, i, PER32, 4), &v, 4); }

static void sync(Index *ix)
{
    ix->S[0] = ix->live;
    ix->S[1] = (int64_t)ix->T;
    memcpy(at(ix->vm, ix->sref), ix->S, sizeof ix->S);
}

/* a new row at the end, live, with every per-row vector's chunk in place */
static void append_row(Index *ix, int64_t rowid, uint32_t len)
{
    uint32_t r = ix->rows++, before = ix->caprows;
    ix->rowid = grow(ix->rowid, &ix->caprows, ix->rows, 8);
    if (ix->caprows != before) {                   /* the parallel arrays follow the rowid array's capacity */
        ix->len = realloc(ix->len, (size_t)ix->caprows * 4);
        ix->gone = realloc(ix->gone, ix->caprows);
        if (!ix->len || !ix->gone) die("out of host memory");
    }
    ix->rowid[r] = rowid; ix->len[r] = len; ix->gone[r] = 0;
    w32(ix, LENS, r, len);
    for (int s = W; s <= TOUCHED; s++) w64(ix, s, r, 0);
    w64(ix, MARKS, r, 0);
    ix->live++;
    ix->T += len;
}

static int cmpn(const char *a, uint32_t an, const char *b, uint32_t bn)
{
    int c = memcmp(a, b, an < bn ? an : bn);
    return c ? c : (an > bn) - (an < bn);
}

/* Step 4a-4d-4: a term's ranges, or its text, still in idx_load's block: not to be freed or grown in place. */
static int in_rblk(const Index *ix, const uint64_t *r) { return ix->rblk && r >= ix->rblk && r < ix->rblk_end; }
static int in_tblk(const Index *ix, const char *s) { return ix->tblk && s >= ix->tblk && s < ix->tblk_end; }

static void add_range(Index *ix, Term *t, uint64_t first, uint64_t count)
{
    if (in_rblk(ix, t->r)) {                       /* a term of the block that grows gets ranges of its own */
        uint64_t *own = malloc(64 * 8);
        if (!own) die("out of host memory");
        memcpy(own, t->r, (size_t)t->nr * 16);
        t->r = own; t->cap = 64;
    }
    t->r = grow(t->r, &t->cap, 2u * (t->nr + 1), 8);
    t->r[2 * t->nr] = first; t->r[2 * t->nr + 1] = count;
    t->nr++;
}

static Term new_term(const char *s, uint32_t n)
{
    Term t = {malloc(n + 1), n, 0, 0, NULL, 0, 0, 0, 0, 0, 0};
    if (!t.s) die("out of host memory");
    memcpy(t.s, s, n); t.s[n] = 0;
    return t;
}

static int validating = 1, chunkslip;
void idx_validate(int on) { validating = on; }
int idx_validating(void) { return validating; }
void idx_chunkslip(int on) { chunkslip = on; }

void idx_load(Index *ix, TrineVM *vm, const uint8_t *f, size_t il)
{
    const char *why = NULL;
    memset(ix, 0, sizeof *ix);
    ix->vm = vm;
    if (validating && idx_check(f, il, &why)) {             /* step 4a-4i: nothing below reads past what it checked */
        char m[200];
        snprintf(m, sizeof m, "the index %s", why);
        die(m);
    }
    if (il < 32 || memcmp(f, "BRAINIX1", 8)) die("not a brain.idx");
    uint32_t N = (uint32_t)rd(f + 8, 4), NT = (uint32_t)rd(f + 12, 4);
    uint64_t NP = rd(f + 24, 8);
    for (int s = POST; s <= TOUCHED; s++) ix->S[s] = put(vm, NULL, NCH * 8);
    ix->S[MARKS] = put(vm, NULL, NCH * 8);
    ix->S[LISTS] = put(vm, NULL, NCH * 8);
    ix->S[14] = put(vm, NULL, PER64 * 8);
    ix->S[15] = put(vm, NULL, PER64 * 4);
    ix->S[10] = put(vm, NULL, KMAX * 8);
    ix->S[11] = put(vm, NULL, KMAX * 8);
    ix->sref = put(vm, ix->S, sizeof ix->S);
    const uint8_t *p = f + 32;
    if ((size_t)N * 12 > il - 32) die("brain.idx has the wrong length");
    /* Step 4a-4d-4: what append_row does for each row, done for a chunk of rows at a time. */
    if (N) {
        ix->rowid = grow(ix->rowid, &ix->caprows, N, 8);
        ix->len = realloc(ix->len, (size_t)ix->caprows * 4);
        ix->gone = realloc(ix->gone, ix->caprows);
        if (!ix->len || !ix->gone) die("out of host memory");
    }
    for (uint32_t i = 0; i < N; i++, p += 12) {
        ix->rowid[i] = (int64_t)rd(p, 8); ix->len[i] = (uint32_t)rd(p + 8, 4); ix->gone[i] = 0;
        ix->T += ix->len[i];
    }
    ix->rows = ix->live = N;
    for (uint32_t r = 0; r < N; r += PER32) {
        uint32_t run = N - r < PER32 ? N - r : PER32;
        memcpy(cell(ix, LENS, r, PER32, 4), ix->len + r, (size_t)run * 4);
    }
    for (int s = W; s <= MARKS; s++) {
        if (s > TOUCHED && s < MARKS) continue;
        for (uint32_t r = 0; r < N; r += PER64)
            memset(cell(ix, s, r, PER64, 8), 0, (size_t)(N - r < PER64 ? N - r : PER64) * 8);
    }
    /* The terms: their text in one block, their first ranges in one array. */
    size_t text = 0;
    const uint8_t *t0 = p;
    for (uint32_t i = 0; i < NT; i++) { uint32_t n = (uint32_t)rd(p, 4); text += (size_t)n + 1; p += 4 + n + 12; }
    ix->term = calloc((size_t)NT + 1, sizeof *ix->term);
    ix->tblk = malloc(text + 1);
    ix->rblk = malloc(((size_t)NT + 1) * 16);
    if (!ix->term || !ix->tblk || !ix->rblk) die("out of host memory");
    char *w = ix->tblk;
    p = t0;
    for (uint32_t i = 0; i < NT; i++) {
        uint32_t n = (uint32_t)rd(p, 4);
        memcpy(w, p + 4, n); w[n] = 0;
        p += 4 + n;
        ix->rblk[2 * (size_t)i] = rd(p, 8); ix->rblk[2 * (size_t)i + 1] = rd(p + 8, 4);
        ix->term[i] = (Term){ w, n, 1, 0, ix->rblk + 2 * (size_t)i, 0, 0, 0, 0, 0, 0 };
        w += n + 1;
        p += 12;
    }
    ix->tblk_end = w; ix->rblk_end = ix->rblk + 2 * (size_t)NT;
    ix->nterm = NT;
    if ((size_t)(p - f) + NP * 8 != il) die("brain.idx has the wrong length");
    for (uint64_t j = 0; j < NP; ) {                /* the postings: a chunk looked up once, not twice a posting */
        uint64_t run = PER64 - j % PER64;
        uint8_t *c = cell(ix, POST, j, PER64, 8);
        if (run > NP - j) run = NP - j;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        memcpy(c, p + 8 * j, (size_t)run * 8);     /* the file's numbers are little-endian, as this machine's */
#else
        for (uint64_t k = 0; k < run; k++) { int64_t v = (int64_t)rd(p + 8 * (j + k), 8); memcpy(c + 8 * k, &v, 8); }
#endif
        if (chunkslip && run > 1) memmove(c, c + 8, (size_t)(run - 1) * 8);     /* the planted fault */
        j += run;
    }
    ix->npost = NP;
    ix->segs = NP ? 1 : 0;
    sync(ix);
}

void idx_free(Index *ix)
{
    for (uint32_t i = 0; ix->term && i < ix->nterm; i++) {
        if (!in_tblk(ix, ix->term[i].s)) free(ix->term[i].s);
        if (!in_rblk(ix, ix->term[i].r)) free(ix->term[i].r);
    }
    free(ix->term); free(ix->tblk); free(ix->rblk);
    free(ix->rowid); free(ix->len); free(ix->gone); free(ix->byid);
    free(ix->xlo); free(ix->xhi); free(ix->arow); free(ix->acol); free(ix->atok); free(ix->abuf);
    memset(ix, 0, sizeof *ix);
}

void idx_delete(Index *ix, int64_t lo, int64_t hi)
{
    ix->xlo = grow(ix->xlo, &ix->capx, ix->nx + 1, 8);
    uint32_t c = ix->capx;
    ix->xhi = realloc(ix->xhi, (size_t)c * 8);
    if (!ix->xhi) die("out of host memory");
    ix->xlo[ix->nx] = lo; ix->xhi[ix->nx] = hi; ix->nx++;
}

void idx_add(Index *ix, int64_t rowid, const uint32_t ncol[4], char **tokens)
{
    uint32_t n = ncol[0] + ncol[1] + ncol[2] + ncol[3];
    ix->arow = grow(ix->arow, &ix->capa, ix->na + 1, 8);
    uint32_t c = ix->capa;
    ix->acol = realloc(ix->acol, (size_t)c * 16);
    if (!ix->acol) die("out of host memory");
    ix->arow[ix->na] = rowid;
    memcpy(ix->acol + 4 * ix->na, ncol, 16);
    ix->na++;
    ix->atok = grow(ix->atok, &ix->captok, (uint64_t)ix->ntok + n, 4);
    for (uint32_t k = 0; k < n; k++) {
        size_t m = strlen(tokens[k]) + 1;
        ix->abuf = grow(ix->abuf, &ix->capbuf, ix->nbuf + m, 1);
        memcpy(ix->abuf + ix->nbuf, tokens[k], m);
        ix->atok[ix->ntok++] = ix->nbuf;
        ix->nbuf += (uint32_t)m;
    }
}

typedef struct { const char *s; uint32_t n; uint64_t p; } TP;

static int cmp_tp(const void *a, const void *b)
{
    const TP *x = a, *y = b;
    int c = cmpn(x->s, x->n, y->s, y->n);
    return c ? c : (x->p > y->p) - (x->p < y->p);
}

static void clear_batch(Index *ix) { ix->nx = ix->na = ix->ntok = ix->nbuf = 0; }

/* the new segment: the added rows' postings by term, appended, and merged into the sorted dictionary */
static void append_segment(Index *ix, uint32_t base)
{
    if (!ix->ntok) return;
    TP *tp = malloc((size_t)ix->ntok * sizeof *tp);
    if (!tp) die("out of host memory");
    uint32_t k = 0;
    for (uint32_t a = 0; a < ix->na; a++)
        for (uint32_t c = 0; c < 4; c++)
            for (uint32_t j = 0; j < ix->acol[4 * a + c]; j++, k++) {
                tp[k].s = ix->abuf + ix->atok[k];
                tp[k].n = (uint32_t)strlen(tp[k].s);
                tp[k].p = (uint64_t)(base + a) << 32 | (uint64_t)c << 24 | j;
            }
    qsort(tp, k, sizeof *tp, cmp_tp);
    for (uint32_t i = 0; i < k; i++) w64(ix, POST, ix->npost + i, (int64_t)tp[i].p);
    Term *nt = malloc(((size_t)ix->nterm + k) * sizeof *nt);
    if (!nt) die("out of host memory");
    uint32_t i = 0, j = 0, m = 0;
    while (i < ix->nterm || j < k) {
        int c = i >= ix->nterm ? 1 : j >= k ? -1 : cmpn(ix->term[i].s, ix->term[i].n, tp[j].s, tp[j].n);
        if (c < 0) { nt[m++] = ix->term[i++]; continue; }
        uint32_t e = j + 1;                        /* the run of this term's postings */
        while (e < k && !cmpn(tp[e].s, tp[e].n, tp[j].s, tp[j].n)) e++;
        Term t = c > 0 ? new_term(tp[j].s, tp[j].n) : ix->term[i++];
        add_range(ix, &t, ix->npost + j, e - j);
        nt[m++] = t;
        j = e;
    }
    free(ix->term);
    ix->term = nt;
    ix->nterm = m;
    ix->npost += k;
    ix->segs++;
    free(tp);
}

const char *idx_commit(Index *ix)
{
    const char *why = NULL;
    uint32_t *del = malloc(((size_t)ix->rows + 1) * 4), nd = 0;
    if (!del) die("out of host memory");
    int64_t top = INT64_MIN;                       /* the largest rowid that stays live */
    for (uint32_t r = 0; r < ix->rows; r++) {
        if (ix->gone[r]) continue;
        uint32_t x = 0;
        while (x < ix->nx && !(ix->rowid[r] >= ix->xlo[x] && ix->rowid[r] < ix->xhi[x])) x++;
        if (x < ix->nx) del[nd++] = r;
        else if (ix->rowid[r] > top) top = ix->rowid[r];
    }
    for (uint32_t a = 0; a < ix->na && !why; a++) {
        if (ix->arow[a] <= top) why = "an added rowid is not above every live one";
        top = ix->arow[a];
        for (uint32_t c = 0; c < 4; c++)
            if (ix->acol[4 * a + c] >= 1u << 24) why = "a column has too many tokens";
    }
    if (!why && (uint64_t)ix->rows + ix->na > (uint64_t)NCH * PER64) why = "too many rows for one guest";
    if (!why && ix->npost + ix->ntok > (uint64_t)NCH * PER64) why = "too many postings for one guest";
    if (!why) {
        for (uint32_t d = 0; d < nd; d++) {
            uint32_t r = del[d];
            ix->gone[r] = 1;
            w64(ix, STAMP, r, -1);
            ix->live--; ix->dead++;
            ix->T -= ix->len[r];
        }
        uint32_t base = ix->rows;
        for (uint32_t a = 0; a < ix->na; a++) {
            const uint32_t *n = ix->acol + 4 * a;
            append_row(ix, ix->arow[a], n[0] + n[1] + n[2] + n[3]);
        }
        append_segment(ix, base);
        sync(ix);
        if (ix->segs > MAX_SEGS || (uint64_t)ix->dead * DEAD_SHARE > ix->live) idx_compact(ix);
    }
    free(del);
    clear_batch(ix);
    return why;
}

void idx_compact(Index *ix)
{
    uint32_t *map = malloc(((size_t)ix->rows + 1) * 4), k = 0;
    uint64_t *buf = malloc((size_t)ix->npost * 8 + 8), m = 0;
    if (!map || !buf) die("out of host memory");
    for (uint32_t r = 0; r < ix->rows; r++) map[r] = ix->gone[r] ? UINT32_MAX : k++;
    uint32_t keep = 0;
    for (uint32_t t = 0; t < ix->nterm; t++) {
        Term *tm = &ix->term[t];
        uint64_t start = m;
        for (uint32_t q = 0; q < tm->nr; q++)         /* segments in order: rows only grow, so this stays sorted */
            for (uint64_t i = tm->r[2 * q]; i < tm->r[2 * q] + tm->r[2 * q + 1]; i++) {
                uint64_t p = (uint64_t)r64(ix, POST, i);
                uint32_t r = map[p >> 32];
                if (r != UINT32_MAX) buf[m++] = (uint64_t)r << 32 | (p & 0xFFFFFFFFu);
            }
        if (m == start) {
            if (!in_tblk(ix, tm->s)) free(tm->s);
            if (!in_rblk(ix, tm->r)) free(tm->r);
            continue;
        }
        tm->nr = 0;
        add_range(ix, tm, start, m - start);
        ix->term[keep++] = *tm;
    }
    ix->nterm = keep;
    for (uint64_t i = 0; i < m; i++) w64(ix, POST, i, (int64_t)buf[i]);
    for (uint32_t r = 0; r < ix->rows; r++)
        if (map[r] != UINT32_MAX) { ix->rowid[map[r]] = ix->rowid[r]; ix->len[map[r]] = ix->len[r]; }
    for (uint32_t r = 0; r < ix->rows; r++) {        /* no dead stamp may survive on a renumbered row */
        if (r < k) { ix->gone[r] = 0; w32(ix, LENS, r, ix->len[r]); }
        w64(ix, STAMP, r, 0);
        w64(ix, QSTAMP, r, 0);
    }
    ix->rows = k;
    ix->npost = m;
    ix->dead = 0;
    ix->segs = m ? 1 : 0;
    free(map);
    free(buf);
}

static uint32_t lower(const Index *ix, const char *s, uint32_t n)
{
    uint32_t lo = 0, hi = ix->nterm;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (cmpn(ix->term[mid].s, ix->term[mid].n, s, n) < 0) lo = mid + 1; else hi = mid;
    }
    return lo;
}

/* ---- A term's list (its rows and its exact part of each row's score), kept in the VM */
static int lists_off;
void idx_lists_off(int off) { lists_off = off; }
void idx_lists(Index *ix, uint64_t words) { ix->lcap = words > (uint64_t)NCH * PER64 ? (uint64_t)NCH * PER64 : words; }

static int listable(const Index *ix) { return ix->lcap && !ix->dead && ix->segs == 1; }

long idx_list_due(Index *ix, const char *s)
{
    if (!listable(ix)) return -1;
    uint32_t n = (uint32_t)strlen(s), i = lower(ix, s, n);
    if (i >= ix->nterm || cmpn(ix->term[i].s, ix->term[i].n, s, n)) return -1;
    Term *t = &ix->term[i];
    if (t->ln || t->uses == 255 || t->nr != 1 || t->r[1] < LIST_MIN) return -1;
    if (t->uses < 254) t->uses++;
    return t->uses >= LIST_AT ? (long)i : -1;
}

/* A listed word's one range of postings, and the rows the store still takes (at most the range). */
int idx_list_range(const Index *ix, long term, uint64_t *first, uint64_t *count, uint64_t *fit)
{
    const Term *t = &ix->term[term];
    if (t->nr != 1 || !t->r[1]) return -1;
    uint64_t room = ix->lcap > ix->lused ? (ix->lcap - ix->lused) / 2 : 0;
    *first = t->r[0]; *count = t->r[1]; *fit = room < t->r[1] ? room : t->r[1];
    return 0;
}

int64_t idx_list_room(Index *ix, long term, uint64_t rows)
{
    (void)term;
    if (!rows || ix->lused + 2 * rows > ix->lcap) return -1;
    for (uint64_t w = ix->lused - ix->lused % PER64; w < ix->lused + 2 * rows; w += PER64) cell(ix, LISTS, w, PER64, 8);
    return (int64_t)ix->lused;
}

void idx_list_set(Index *ix, long term, uint64_t first, uint64_t rows, uint64_t kept)
{
    Term *t = &ix->term[term];
    t->lfirst = first; t->ln = (uint32_t)kept; t->lh = 0;
    ix->lused = first + 2 * rows;
    ix->lbuilt++;
}

void idx_list_none(Index *ix, long term) { ix->term[term].uses = 255; }

long idx_list_head(const Index *ix, const char *s, uint64_t *first, uint32_t *head, uint32_t *rows)
{
    if (!listable(ix)) return -1;
    uint32_t n = (uint32_t)strlen(s), i = lower(ix, s, n);
    if (i >= ix->nterm || cmpn(ix->term[i].s, ix->term[i].n, s, n) || !ix->term[i].ln) return -1;
    *first = ix->term[i].lhead; *head = ix->term[i].lh; *rows = ix->term[i].ln;
    return (long)i;
}

void idx_head_due(Index *ix, long term) { ix->term[term].lh = HEAD_DUE; }

void idx_head_set(Index *ix, long term, uint64_t first, uint64_t head)
{
    Term *t = &ix->term[term];
    if (!head) { t->lh = HEAD_NONE; return; }
    t->lhead = first; t->lh = (uint16_t)head;
    ix->lused = first + 2 * head;
}

static int dense_shift;
void idx_dense_shift(int on) { dense_shift = on; }

long idx_dense_due(const Index *ix, const char *s, uint64_t *first, uint64_t *end)
{
    if (!listable(ix)) return -1;
    uint32_t n = (uint32_t)strlen(s), i = lower(ix, s, n);
    if (i >= ix->nterm || cmpn(ix->term[i].s, ix->term[i].n, s, n)) return -1;
    const Term *t = &ix->term[i];
    if (!t->ln || t->ldense || (uint64_t)t->ln * DENSE_DIV < ix->rows) return -1;
    *first = t->lfirst; *end = t->lfirst + 2 * (uint64_t)t->ln;
    return (long)i;
}

int64_t idx_dense_room(Index *ix, uint64_t *chunks)
{
    uint64_t at = (ix->lused + PER64 - 1) / PER64, need = (ix->rows + PER64 - 1) / PER64;
    if ((at + need) * PER64 > ix->lcap || ix->ldwords + need * PER64 > ix->lcap / 2) return -1;
    for (uint64_t c = at; c < at + need; c++) cell(ix, LISTS, c * PER64, PER64, 8);
    ix->lused = (at + need) * PER64;
    ix->ldwords += need * PER64;
    *chunks = need;
    return (int64_t)at;
}

void idx_dense_set(Index *ix, long term, int64_t chunk)
{
    ix->term[term].ldense = chunk < 0 ? DENSE_NONE : (uint32_t)chunk + 1;
    if (chunk >= 0) ix->ldense++;
}

static long windows_min = WINDOWS_DEFAULT;
void idx_windows(long entries) { windows_min = entries < 0 ? WINDOWS_DEFAULT : entries; }

size_t idx_query_bulk(Index *ix, int64_t *q, char **tok, const long *nt, const int *prefix, long np,
                      int short_by_one)
{
    size_t cap = QMAX / 8, w = 4;
    uint64_t entries = 0;
    long lists = 0;
    if (!listable(ix) || np < 1 || 4 + 2 * (size_t)np > cap) return 0;
    for (long ph = 0; ph < np; ph++) {
        if (nt[ph] != 1 || prefix[ph]) return 0;
        uint32_t n = (uint32_t)strlen(tok[ph]), i = lower(ix, tok[ph], n);
        if (i >= ix->nterm || cmpn(ix->term[i].s, ix->term[i].n, tok[ph], n)) continue;    /* not held: nothing */
        const Term *t = &ix->term[i];
        if (!t->ln) return 0;
        if (t->ldense && t->ldense != DENSE_NONE) {          /* Find.tasm's bulk reads it below zero */
            q[w++] = -(int64_t)t->ldense - (dense_shift ? 1 : 0);
            q[w++] = 0;
        } else {
            q[w++] = (int64_t)t->lfirst;
            q[w++] = (int64_t)(t->lfirst + 2 * (uint64_t)(t->ln - (short_by_one && t->ln > 1 ? 1 : 0)));
        }
        entries += t->ln;
        lists++;
    }
    if (!lists || entries < (uint64_t)windows_min) return 0;
    for (size_t i = 4; i < w; i += 2)                        /* A dense form goes first: the window */
        if (q[i] < 0) {                                      /* starts as a copy of it                         */
            int64_t a = q[4], b = q[5];
            q[4] = q[i]; q[5] = q[i + 1]; q[i] = a; q[i + 1] = b;
            ix->lstart++;
            break;
        }
    q[0] = -lists; q[1] = ix->S[LISTS]; q[2] = ix->S[14]; q[3] = ix->S[15];
    ix->lbulk++;
    return w;
}

/* A phrase of several tokens is walked from its least frequent one, for a program that reads the
 * tokens' places (find.tasm's export `phrase1`). */
static int phrase_drive;
void idx_phrase_drive(int on) { if (phrase_drive != on) phrase_drive = on; }

size_t idx_query(Index *ix, int64_t *q, char **tok, const long *nt, const int *prefix, long np)
{
    const size_t cap = QMAX / 8;
    size_t w = 1 + (size_t)np, t = 0;
    if (w > cap) return 0;
    q[0] = np;
    for (long ph = 0; ph < np; ph++) {
        size_t base = w;
        size_t slots = phrase_drive && nt[ph] > 1 ? 2 * (size_t)nt[ph] : (size_t)nt[ph];    /* offsets, then places */
        long least = 0;
        uint64_t fewest = 0;
        if (nt[ph] < 1 || base + 1 + slots > cap) return 0;
        q[1 + ph] = (int64_t)(base * 8);
        q[base] = nt[ph];
        w = base + 1 + slots;
        for (long k = 0; k < nt[ph]; k++) {
            const char *s = tok[t++];
            uint32_t n = (uint32_t)strlen(s), i = lower(ix, s, n), nr = 0;
            if (w + 1 > cap) return 0;
            q[base + 1 + k] = (int64_t)(w * 8);
            size_t cnt = w++;
            int pre = prefix[ph] && k == nt[ph] - 1;
            if (nt[ph] == 1 && !pre && !lists_off && listable(ix) && i < ix->nterm && ix->term[i].ln
                && !cmpn(ix->term[i].s, ix->term[i].n, s, n)) {       /* Find.tasm's lst_phr reads these */
                if (w + 2 > cap) return 0;
                q[base] = -1;
                q[cnt] = (int64_t)ix->term[i].lfirst; q[w++] = (int64_t)ix->term[i].ln; q[w++] = ix->S[LISTS];
                ix->luses++;
                continue;
            }
            for (; i < ix->nterm; i++) {
                const Term *tm = &ix->term[i];
                if (pre ? tm->n < n || memcmp(tm->s, s, n) : cmpn(tm->s, tm->n, s, n)) break;
                for (uint32_t g = 0; g < tm->nr; g++, nr++) {
                    if (w + 2 > cap) return 0;
                    q[w++] = (int64_t)tm->r[2 * g]; q[w++] = (int64_t)tm->r[2 * g + 1];
                }
                if (!pre) break;
            }
            q[cnt] = nr;
            uint64_t have = 0;
            for (uint32_t g = 0; g < nr; g++) have += (uint64_t)q[cnt + 2 + 2 * g];
            if (k == 0 || have < fewest) { fewest = have; least = k; }
        }
        if (slots > (size_t)nt[ph] && least > 0) {          /* walked from token `least`: it stands first */
            int64_t *off = q + base + 1, *place = off + nt[ph], first = off[least];
            memmove(off + 1, off, (size_t)least * 8);
            off[0] = first;
            for (long s = 0; s < nt[ph]; s++) place[s] = s == 0 ? 0 : (s <= least ? s - 1 : s) - least;
            q[base] = nt[ph] | (int64_t)1 << 32;
        }
    }
    return w;
}

static int by_rowid(const void *a, const void *b)
{
    int64_t x = (int64_t)((const uint64_t *)a)[0], y = (int64_t)((const uint64_t *)b)[0];
    return (x > y) - (x < y);
}

static int mark_skip;                   /* a control: a run's last id is not marked */
void idx_mark_skip(int on) { mark_skip = on; }

/* The rows holding the ids get the mark; how many did. The table of rows by id is walked forward from
 * the last id found, by a doubling step and a binary search inside it (a filter's ids rise); an id below the one
 * before starts from the table's start. The marks' chunk last written stays in hand: nothing here moves it. */
long idx_mark_run(Index *ix, const int64_t *rowid, long n, int64_t mark)
{
    if (!ix->byid || ix->byid_rows != ix->rows) {              /* the host's index does not change after loading */
        free(ix->byid);
        ix->byid = malloc(((size_t)ix->rows + 1) * 16);
        if (!ix->byid) die("out of host memory");
        ix->nbyid = 0;
        for (uint32_t r = 0; r < ix->rows; r++)
            if (!ix->gone[r]) { ix->byid[2 * ix->nbyid] = (uint64_t)ix->rowid[r]; ix->byid[2 * ix->nbyid++ + 1] = r; }
        qsort(ix->byid, ix->nbyid, 16, by_rowid);
        ix->byid_rows = ix->rows;
    }
    size_t at = 0;
    long marked = 0;
    uint64_t chunk = UINT64_MAX;
    uint8_t *cells = NULL;
    if (mark_skip && n > 0) n--;
    for (long i = 0; i < n; i++) {
        int64_t id = rowid[i];
        if (i && id < rowid[i - 1]) at = 0;
        size_t lo = at, step = 1;
        while (lo + step < ix->nbyid && (int64_t)ix->byid[2 * (lo + step)] < id) { lo += step; step *= 2; }
        size_t hi = lo + step < ix->nbyid ? lo + step : ix->nbyid;      /* the first entry not below id: in [lo, hi] */
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if ((int64_t)ix->byid[2 * mid] < id) lo = mid + 1; else hi = mid;
        }
        at = lo;
        if (lo == ix->nbyid || (int64_t)ix->byid[2 * lo] != id) continue;
        uint64_t row = ix->byid[2 * lo + 1];
        if (row / PER64 != chunk) { chunk = row / PER64; cells = cell(ix, MARKS, chunk * PER64, PER64, 8); }
        memcpy(cells + (row % PER64) * 8, &mark, 8);
        marked++;
    }
    return marked;
}
