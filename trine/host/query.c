/* CuttleSearch: a query, tokenized and ranked in Trine (query.h). */
#include "query.h"
#include "brainidx.h"
#include "memhost.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PHRASES 1024        /* a q of 1,025 bytes holds up to 513 words; the brain host had 512 */
#define MAX_PHRASE_TOKENS 4096

struct Query {
    TrineImage *timg; TrineJit *tjit; TrineVM *tvm; MemIO tio; int started;   /* the tokenizer */
    TrineImage *fimg; TrineJit *fjit; TrineVM *fvm; Index ix;                  /* find */
    int64_t qref, oref, serial;
    uint32_t harvest, head, dense, mklist, shead; int lists;   /* find.tasm's exported routines; lists 0: none */
    int cover;                              /* The program knows mode 3 (it exports `cover`) */
    int64_t mark; int markmode;             /* row marks (4a-2): the current set's mark, and 0, 1, 2 or 3 */
    int64_t words[QMAX / 8], rowid[KMAX], score[KMAX];
    char *tok; size_t ntok_b, captok_b;     /* every token of this query, each ended by a 0 */
    size_t *toff; size_t ntok, captok;      /* where each starts in tok */
    char **tp; size_t captp;
    uint8_t *rec; size_t caprec;
};

static long list_mb = 64;
static int list_short;
void query_lists(long megabytes) { list_mb = megabytes < 0 ? 0 : megabytes > 1024 ? 1024 : megabytes; }
void query_list_control(int which) { list_short = which; idx_dense_shift(which == 4); }
static int phrase_first;                /* a control: every phrase walked from its first token */
void query_phrase_control(int first) { phrase_first = first; }
void query_windows(long entries) { idx_windows(entries); }
void query_list_stats(const Query *q, uint64_t *built, uint64_t *words, uint64_t *uses, uint64_t *heads,
                      uint64_t *windows, uint64_t *dense, uint64_t *starts, uint64_t *shorts)
{
    *shorts = q->ix.lshort;
    *built = q->ix.lbuilt; *words = q->ix.lused; *uses = q->ix.luses; *heads = q->ix.lheads;
    *windows = q->ix.lbulk; *dense = q->ix.ldense; *starts = q->ix.lstart;
}

/* A profile for choosing the next step, off unless CS_QPROF names a file: at the process's end one line is
 * appended to it, the queries and the find program's steps by class: no marks or marks, then answered from a
 * head, by windows, or the older way (lists and the walk). */
static uint64_t qprof_n[2][3], qprof_steps[2][3];
static const char *qprof_path;
static void qprof_write(void)
{
    FILE *f = fopen(qprof_path, "a");
    if (!f) return;
    for (int m = 0; m < 2; m++)
        fprintf(f, "%s head %llu %llu windows %llu %llu other %llu %llu%s", m ? "marks" : "nomarks",
                (unsigned long long)qprof_n[m][0], (unsigned long long)qprof_steps[m][0],
                (unsigned long long)qprof_n[m][1], (unsigned long long)qprof_steps[m][1],
                (unsigned long long)qprof_n[m][2], (unsigned long long)qprof_steps[m][2], m ? "\n" : "  ");
    fclose(f);
}
static void qprof(int marks, int kind, uint64_t steps)
{
    static int asked;
    if (!asked) { asked = 1; qprof_path = getenv("CS_QPROF"); if (qprof_path) atexit(qprof_write); }
    if (qprof_path) { qprof_n[marks][kind]++; qprof_steps[marks][kind] += steps; }
}

static int grow(void **p, size_t *cap, size_t need, size_t w)
{
    if (need <= *cap) return 0;
    size_t c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    void *q = realloc(*p, c * w);
    if (!q) return -1;
    *p = q; *cap = c;
    return 0;
}

/* Tokenize text[0..n) with the resident VM, appending its tokens. Returns how many, or -1. */
static long tokenize(Query *q, const char *text, size_t n, char *err, size_t errn)
{
    if (n > 0xFFFFFFFFu || grow((void **)&q->rec, &q->caprec, n + 4, 1)) { snprintf(err, errn, "query too long"); return -1; }
    for (int b = 0; b < 4; b++) q->rec[b] = (uint8_t)(n >> (8 * b));
    memcpy(q->rec + 4, text, n);
    q->tio.in = q->rec; q->tio.in_n = n + 4; q->tio.in_pos = 0; q->tio.out_n = 0;
    int trap = mem_run(q->tvm, q->timg, &q->tio, !q->started);
    q->started = 1;
    if (trap != TRAP_HOST || q->tio.in_pos != q->tio.in_n) {
        snprintf(err, errn, "the tokenizer stopped: %s at pc %u", trine_trap_name(trap), trine_vm_pc(q->tvm));
        return -1;
    }
    const uint8_t *o = q->tio.out;
    size_t p = 0, on = q->tio.out_n;
    long got = 0;
    for (;;) {
        if (on - p < 2) { snprintf(err, errn, "the tokenizer's output is short"); return -1; }
        size_t len = (size_t)o[p] | (size_t)o[p + 1] << 8;
        p += 2;
        if (len == 0xFFFF) break;
        if (on - p < len || grow((void **)&q->tok, &q->captok_b, q->ntok_b + len + 1, 1) ||
            grow((void **)&q->toff, &q->captok, q->ntok + 1, sizeof *q->toff)) {
            snprintf(err, errn, "the tokenizer's output is malformed"); return -1;
        }
        q->toff[q->ntok++] = q->ntok_b;
        memcpy(q->tok + q->ntok_b, o + p, len);
        q->ntok_b += len;
        q->tok[q->ntok_b++] = 0;
        p += len; got++;
    }
    return got;
}

static int word_char(unsigned char c) { return c == '_' || c >= 0x80 || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z'); }
static int space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

/* The phrase grammar: quoted phrases, each maybe followed by `*`; between them only
 * spaces, parentheses and the word OR. Fills nt[] and pre[] per phrase that has tokens; -1 if malformed. */
static long parse_match(Query *q, const char *m, size_t n, long *nt, int *pre, char *err, size_t errn)
{
    long np = 0;
    int prev_word = 0;
    for (size_t i = 0; i < n; ) {
        char c = m[i];
        if (c == '"') {
            size_t j = i + 1;
            while (j < n && m[j] != '"') j++;
            if (j >= n) break;                                  /* an unclosed quote: malformed */
            int star = j + 1 < n && m[j + 1] == '*';
            long t = tokenize(q, m + i + 1, j - i - 1, err, errn);
            if (t < 0) return -1;
            if (t > 0) {
                if (np == MAX_PHRASES || t > MAX_PHRASE_TOKENS) { snprintf(err, errn, "query too large"); return -1; }
                nt[np] = t; pre[np++] = star;
            }
            i = j + 1 + (size_t)star; prev_word = 0;
            continue;
        }
        if (space(c) || c == '(' || c == ')') { i++; prev_word = 0; continue; }
        if (c == 'O' && i + 1 < n && m[i + 1] == 'R' && !prev_word && (i + 2 == n || !word_char((unsigned char)m[i + 2]))) {
            i += 2; prev_word = 1;
            continue;
        }
        snprintf(err, errn, "malformed match");
        return -1;
    }
    size_t quotes = 0;                                          /* an unclosed quote is malformed */
    for (size_t i = 0; i < n; i++) quotes += m[i] == '"';
    if (quotes & 1) { snprintf(err, errn, "malformed match"); return -1; }
    return np;
}

/* idx_load, whose faults come back here; -1 with the reason. */
static int load_soft(Query *q, const Bytes *idx, char *err, size_t errn)
{
    jmp_buf back;
    if (setjmp(back)) {
        snprintf(err, errn, "%s", idx_why());
        idx_soft(NULL);
        return -1;
    }
    idx_soft(&back);
    idx_load(&q->ix, q->fvm, idx->b, idx->n);
    idx_soft(NULL);
    return 0;
}

static Query *open_as(Prog qtok, Prog find, const Bytes *idx, int jit, int soft, char *err, size_t errn)
{
    Query *q = calloc(1, sizeof *q);
    if (!q) { snprintf(err, errn, "out of host memory"); return NULL; }
    q->tio.pause = 1;
    q->serial = 1;
    TrineOptions opt = TRINE_OPTIONS_INIT;      /* The find VM holds the lists beside the index */
    int opened = !prog_open(qtok.b, qtok.n, jit, &q->timg, &q->tjit, err, errn)
                 && !trine_vm_new(&q->tvm, q->timg, NULL, q->tjit, NULL)
                 && !prog_open(find.b, find.n, jit, &q->fimg, &q->fjit, err, errn);
    if (opened) {
        uint32_t at;
        q->cover = !trine_image_lookup(q->fimg, "cover", &at);
        idx_phrase_drive(!phrase_first && !trine_image_lookup(q->fimg, "phrase1", &at));
        q->lists = list_mb > 0 && !trine_image_lookup(q->fimg, "harvest", &q->harvest)
                   && !trine_image_lookup(q->fimg, "head", &q->head)
                   && !trine_image_lookup(q->fimg, "dense", &q->dense)
                   && !trine_image_lookup(q->fimg, "mklist", &q->mklist)
                   && !trine_image_lookup(q->fimg, "shead", &q->shead);
        if (q->lists) opt.mem = trine_image_mem(q->fimg) + (uint32_t)list_mb * 1048576u;
        opened = !trine_vm_new(&q->fvm, q->fimg, NULL, q->fjit, q->lists ? &opt : NULL);
    }
    if (!opened) {
        if (!*err) snprintf(err, errn, "cannot open a VM");
        query_close(q);
        return NULL;
    }
    if (!soft) idx_load(&q->ix, q->fvm, idx->b, idx->n);
    else if (load_soft(q, idx, err, errn)) { query_close(q); return NULL; }
    if (q->lists) idx_lists(&q->ix, (uint64_t)list_mb * 1048576u / 8);
    if (trine_host_put(q->fvm, NULL, QMAX, &q->qref) || trine_host_put(q->fvm, NULL, KMAX * 16 + 24, &q->oref)) {
        snprintf(err, errn, "guest memory is full");
        query_close(q);
        return NULL;
    }
    return q;
}

Query *query_open(Prog qtok, Prog find, const Bytes *idx, int jit, char *err, size_t errn)
{
    return open_as(qtok, find, idx, jit, 0, err, errn);
}

Query *query_open_soft(Prog qtok, Prog find, const Bytes *idx, int jit, char *err, size_t errn)
{
    return open_as(qtok, find, idx, jit, 1, err, errn);
}

unsigned query_rows(const Query *q) { return q->ix.live; }

static long nt[MAX_PHRASES]; static int pre[MAX_PHRASES];      /* the phrases of the query being run */

long query_phrases(Query *q, const char *match, size_t len, char ***tok, const long **pnt, const int **ppre,
                   char *err, size_t errn)
{
    q->ntok = q->ntok_b = 0;
    long np = parse_match(q, match, len, nt, pre, err, errn);
    if (np < 0) return -1;
    if (grow((void **)&q->tp, &q->captp, q->ntok + 1, sizeof *q->tp)) { snprintf(err, errn, "out of host memory"); return -1; }
    for (size_t i = 0; i < q->ntok; i++) q->tp[i] = q->tok + q->toff[i];
    *tok = q->tp; *pnt = nt; *ppre = pre;
    return np;
}

/* The list of the term `term`: find.tasm's mklist runs along the word's one range of
 * postings and writes each row and its exact part of a score into the store. Whatever fails leaves the term
 * without a list, and the query that asked goes the old way. */
static void make_list(Query *q, long term, char *tok)
{
    uint64_t pfirst, pcount, fit;
    (void)tok;
    if (idx_list_range(&q->ix, term, &pfirst, &pcount, &fit)) return;
    int64_t first = fit ? idx_list_room(&q->ix, term, fit) : -1;
    if (first < 0) { idx_list_none(&q->ix, term); return; }
    trine_vm_set_reg(q->fvm, 1, q->ix.sref); trine_vm_set_reg(q->fvm, 2, (int64_t)pfirst);
    trine_vm_set_reg(q->fvm, 3, (int64_t)(pfirst + pcount)); trine_vm_set_reg(q->fvm, 4, q->ix.S[13]);
    trine_vm_set_reg(q->fvm, 5, first); trine_vm_set_reg(q->fvm, 6, (int64_t)fit);
    if (trine_vm_call(q->fvm, q->mklist, 0) != TRAP_NONE) return;
    int64_t bad = trine_vm_reg(q->fvm, 0), rows = trine_vm_reg(q->fvm, 1);
    if (bad || rows <= 0) { idx_list_none(&q->ix, term); return; }     /* no room, or a number not above zero */
    idx_list_set(&q->ix, term, (uint64_t)first, (uint64_t)rows,
                 (uint64_t)(list_short == 1 && rows > 1 ? rows - 1 : rows));
}

/* The head of a listed word, made when a query first wants it. The word's
 * query is run from its list for LIST_HEAD rows with no marks; harvest copies the output into the store. */
static void make_head(Query *q, long term, char *tok)
{
    long one = 1; int nopre = 0;
    int64_t *qp; uint32_t qn;
    uint8_t *o; uint32_t on;
    size_t w = idx_query(&q->ix, q->words, &tok, &one, &nopre, 1);
    if (!w || trine_host_get(q->fvm, q->qref, (void **)&qp, &qn)
        || trine_host_get(q->fvm, q->oref, (void **)&o, &on)) return;
    memcpy(qp, q->words, w * 8);
    int64_t tail[3] = { q->ix.S[12], 0, 0 };
    memcpy(o + KMAX * 16, tail, sizeof tail);
    trine_vm_set_reg(q->fvm, 1, q->ix.sref); trine_vm_set_reg(q->fvm, 2, q->qref); trine_vm_set_reg(q->fvm, 3, q->oref);
    trine_vm_set_reg(q->fvm, 4, LIST_HEAD); trine_vm_set_reg(q->fvm, 5, q->serial);
    q->serial += 3;
    if (trine_vm_call(q->fvm, trine_image_entry(q->fimg), 0) != TRAP_NONE) return;
    int64_t head = trine_vm_reg(q->fvm, 0);
    int64_t first = head > 0 && head <= (int64_t)LIST_HEAD ? idx_list_room(&q->ix, term, (uint64_t)head) : -1;
    if (first >= 0) {
        trine_vm_set_reg(q->fvm, 1, q->ix.sref); trine_vm_set_reg(q->fvm, 2, 0);
        trine_vm_set_reg(q->fvm, 3, first); trine_vm_set_reg(q->fvm, 4, q->ix.S[13]);
        trine_vm_set_reg(q->fvm, 5, q->oref); trine_vm_set_reg(q->fvm, 6, head);
        if (trine_vm_call(q->fvm, q->harvest, 0) != TRAP_NONE) first = -1;
    }
    idx_head_set(&q->ix, term, (uint64_t)(first < 0 ? 0 : first), (uint64_t)(first < 0 ? 0 : head));
}

/* The head of a list of at most LIST_HEAD rows, made from the list when the word is first asked
 * alone: find.tasm's shead puts the list's entries in a head's order, with no query. */
static void make_short_head(Query *q, long term, uint32_t rows)
{
    int64_t first = idx_list_room(&q->ix, term, rows);
    if (first >= 0) {
        trine_vm_set_reg(q->fvm, 1, q->ix.S[13]); trine_vm_set_reg(q->fvm, 2, (int64_t)q->ix.term[term].lfirst);
        trine_vm_set_reg(q->fvm, 3, rows); trine_vm_set_reg(q->fvm, 4, first); trine_vm_set_reg(q->fvm, 5, q->oref);
        if (trine_vm_call(q->fvm, q->shead, 0) != TRAP_NONE) first = -1;
    }
    idx_head_set(&q->ix, term, (uint64_t)(first < 0 ? 0 : first), (uint64_t)(first < 0 ? 0 : rows));
    if (first >= 0) q->ix.lshort++;
}

int query_run(Query *q, char mode, const char *text, size_t len, long k, Hits *h, char *err, size_t errn)
{
    memset(h, 0, sizeof *h);
    h->rowid = q->rowid; h->score = q->score;
    if (k < 0 || k > (long)KMAX) { snprintf(err, errn, "k must be 0..%u", KMAX); return -1; }
    q->ntok = q->ntok_b = 0;
    long np;
    if (mode == 'M') {
        np = parse_match(q, text, len, nt, pre, err, errn);
    } else if (mode == 'P') {                                   /* H4's control only: q as ONE phrase */
        long t = tokenize(q, text, len, err, errn);
        if (t > MAX_PHRASE_TOKENS) { snprintf(err, errn, "query too large"); return -1; }
        np = t > 0 ? 1 : t;
        nt[0] = t; pre[0] = 0;
    } else {
        np = tokenize(q, text, len, err, errn);
        if (np > MAX_PHRASES) { snprintf(err, errn, "query too large"); return -1; }
        for (long i = 0; i < np; i++) { nt[i] = 1; pre[i] = 0; }
    }
    if (np < 0) return -1;
    if (np == 0 || !q->ix.live) return 0;
    if (grow((void **)&q->tp, &q->captp, q->ntok, sizeof *q->tp)) { snprintf(err, errn, "out of host memory"); return -1; }
    for (size_t i = 0; i < q->ntok; i++) q->tp[i] = q->tok + q->toff[i];
    uint64_t before = trine_vm_steps(q->fvm);
    if (q->lists) {                             /* A word asked for alone in a phrase, at its second use */
        size_t t = 0;
        for (long ph = 0; ph < np; t += (size_t)nt[ph], ph++) {
            long term = nt[ph] == 1 && !pre[ph] ? idx_list_due(&q->ix, q->tp[t]) : -1;
            if (term >= 0) make_list(q, term, q->tp[t]);
            uint64_t df, de, dc;                /* A very common word's dense form, when first wanted */
            term = np > 1 && nt[ph] == 1 && !pre[ph] && !q->markmode    /* a query of one word reads a head */
                   ? idx_dense_due(&q->ix, q->tp[t], &df, &de) : -1;
            if (term >= 0) {
                int64_t chunk = idx_dense_room(&q->ix, &dc);
                if (chunk >= 0) {
                    trine_vm_set_reg(q->fvm, 1, q->ix.S[13]); trine_vm_set_reg(q->fvm, 2, (int64_t)df);
                    trine_vm_set_reg(q->fvm, 3, (int64_t)de); trine_vm_set_reg(q->fvm, 4, chunk);
                    trine_vm_set_reg(q->fvm, 5, (int64_t)dc);
                    if (trine_vm_call(q->fvm, q->dense, 0) != TRAP_NONE) chunk = -1;
                }
                idx_dense_set(&q->ix, term, chunk);
            }
        }
    }
    int64_t *qp; uint32_t qn;
    uint8_t *o; uint32_t on;
    uint64_t hfirst; uint32_t hn, hrows;        /* One listed word, no marks, k within its head */
    long hterm = q->lists && np == 1 && nt[0] == 1 && !pre[0] && !q->markmode
                 ? idx_list_head(&q->ix, q->tp[0], &hfirst, &hn, &hrows) : -1;
    if (hterm >= 0 && !hn && hrows <= LIST_HEAD && list_short != 5) {   /* A short list's head now */
        make_short_head(q, hterm, hrows);
        idx_list_head(&q->ix, q->tp[0], &hfirst, &hn, &hrows);
    } else if (hterm >= 0 && !hn) idx_head_due(&q->ix, hterm);  /* Asked alone once: no head yet */
    else if (hterm >= 0 && hn == HEAD_DUE) {                /* asked alone again: its head is made now */
        make_head(q, hterm, q->tp[0]);
        idx_list_head(&q->ix, q->tp[0], &hfirst, &hn, &hrows);
    }
    if (hterm >= 0 && hn && hn < HEAD_DUE && ((uint64_t)k <= hn || hn == hrows)) {
        long want = (uint64_t)k < hn ? k : (long)hn;
        trine_vm_set_reg(q->fvm, 1, q->ix.S[13]);
        trine_vm_set_reg(q->fvm, 2, (int64_t)hfirst + (list_short == 2 ? 2 : 0));
        trine_vm_set_reg(q->fvm, 3, q->oref); trine_vm_set_reg(q->fvm, 4, want);
        int trap = trine_vm_call(q->fvm, q->head, 0);
        if (trap != TRAP_NONE) {
            snprintf(err, errn, "find: trap %s at pc %u", trine_trap_name(trap), trine_vm_pc(q->fvm));
            return -1;
        }
        q->ix.lheads++;
        h->steps = trine_vm_steps(q->fvm) - before;
        h->rows = (long)trine_vm_reg(q->fvm, 0); h->matched = (long)hrows;
        qprof(0, 0, h->steps);
        goto read;
    }
    size_t w = q->lists && !q->markmode                     /* Every phrase a listed word: by windows */
               ? idx_query_bulk(&q->ix, q->words, q->tp, nt, pre, np, list_short == 3) : 0;
    if (!w) w = idx_query(&q->ix, q->words, q->tp, nt, pre, np);
    if (!w) { snprintf(err, errn, "query too large"); return -1; }
    if (trine_host_get(q->fvm, q->qref, (void **)&qp, &qn)) { snprintf(err, errn, "a reference went stale"); return -1; }
    memcpy(qp, q->words, w * 8);
    trine_vm_set_reg(q->fvm, 1, q->ix.sref); trine_vm_set_reg(q->fvm, 2, q->qref); trine_vm_set_reg(q->fvm, 3, q->oref);
    trine_vm_set_reg(q->fvm, 4, k); trine_vm_set_reg(q->fvm, 5, q->serial);
    if (trine_host_get(q->fvm, q->oref, (void **)&o, &on)) { snprintf(err, errn, "a reference went stale"); return -1; }
    int64_t tail[3] = { q->ix.S[12], q->mark, q->markmode };    /* find.tasm reads these at the output's end */
    memcpy(o + KMAX * 16, tail, sizeof tail);
    q->serial += np + 2;
    int trap = trine_vm_call(q->fvm, trine_image_entry(q->fimg), 0);
    if (trap != TRAP_NONE) { snprintf(err, errn, "find: trap %s at pc %u", trine_trap_name(trap), trine_vm_pc(q->fvm)); return -1; }
    h->steps = trine_vm_steps(q->fvm) - before;
    h->rows = (long)trine_vm_reg(q->fvm, 0); h->matched = (long)trine_vm_reg(q->fvm, 1);
    qprof(q->markmode != 0, q->words[0] < 0 ? 1 : 2, h->steps);
read:
    if (idx_validating() && (h->rows < 0 || h->rows > (long)KMAX)) {      /* step 4a-4i: the program's numbers */
        snprintf(err, errn, "find: more rows found than its table holds"); h->rows = 0; return -1;
    }
    if (trine_host_get(q->fvm, q->oref, (void **)&o, &on)) { snprintf(err, errn, "a reference went stale"); return -1; }
    for (long r = 0; r < h->rows; r++) {
        int64_t row;
        memcpy(&row, o + 16 * r, 8); memcpy(&q->score[r], o + 16 * r + 8, 8);
        if (idx_validating() && (row < 0 || (uint64_t)row >= q->ix.rows)) {
            snprintf(err, errn, "find: a row the index does not hold"); h->rows = 0; return -1;
        }
        q->rowid[r] = q->ix.rowid[row];
    }
    return 0;
}

long query_mark(Query *q, int mode, const int64_t *rowid, long n)
{
    long marked = 0;
    if (mode == 3 && !q->cover) mode = 1;   /* an older find program: mode 1 gives the same rows, ranked */
    q->markmode = mode;
    if (!mode) return 0;
    q->mark++;
    marked = idx_mark_run(&q->ix, rowid, n, q->mark);
    return marked;
}

void query_close(Query *q)
{
    if (!q) return;
    trine_vm_free(q->tvm); trine_jit_free(q->tjit); trine_image_free(q->timg);
    trine_vm_free(q->fvm); trine_jit_free(q->fjit); trine_image_free(q->fimg);
    idx_free(&q->ix);
    free(q->tio.out); free(q->tok); free(q->toff); free(q->tp); free(q->rec);
    free(q);
}
