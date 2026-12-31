/* The rows of a database as the builder takes them (readrows.h). CuttleDB gives a row a line, 2.6
 * microseconds each, and any number of threads may ask at once: each reads a part of the table into its own memory. */
#include "readrows.h"
#include "filter.h"
#include "trine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIRST 8                 /* the first searched cell: title, section, body, tags */
#define BODY  10
#define CELLS 12
#define MORE  6                 /* the table of the bodies' further pieces: row number, part, text */
#define REPLY (1 << 17)         /* a line is at most 64 KB (CuttleDB), and so is a row */
#define PARTS 16
#define EACH  4000              /* rows for which one more thread pays */

/* A row of docs, or a piece of a long body, as it stands in the memory of the thread that read it. */
typedef struct {
    int64_t id; const uint8_t *p; size_t at, n; long part;
    int32_t loc; uint32_t dbrow; uint8_t kind, status;
} Span;
static int by_id(const void *a, const void *b)
{
    const Span *x = a, *y = b;
    return x->id != y->id ? (x->id > y->id) - (x->id < y->id) : (x->part > y->part) - (x->part < y->part);
}

typedef struct { uint8_t *b; size_t n, cap; } Buf;
static int put(Buf *o, const void *p, size_t n)
{
    if (o->n + n > o->cap) {
        size_t c = o->cap ? o->cap : 1 << 20;
        while (c < o->n + n) c *= 2;
        uint8_t *nb = realloc(o->b, c);
        if (!nb) return -1;
        o->b = nb; o->cap = c;
    }
    memcpy(o->b + o->n, p, n);
    o->n += n;
    return 0;
}

/* Row `row` of a table, unescaped in the reply's own place r[0..REPLY): where each cell starts and how long it is. How
 * many cells, or -1. */
static int row_cells(long hid, int table, long row, char *r, char **cell, size_t *len, int max)
{
    char cmd[64];
    int c = 0;
    snprintf(cmd, sizeof cmd, "GET %ld %d %ld", hid, table, row);
    int n = filter_line_to(cmd, r, REPLY);
    if (n < 5 || strncmp(r, "+OK ", 4)) return -1;
    char *w = r + 4;
    const char *p = w, *end = r + n;
    cell[0] = w;
    for (; p < end; p++) {
        if (*p == '\\' && p + 1 < end) { p++; *w++ = *p == 'n' ? '\n' : *p == 'r' ? '\r' : *p; }
        else if (*p == ',') { len[c] = (size_t)(w - cell[c]); *w++ = 0; if (++c == max) return c; cell[c] = w; }
        else *w++ = *p;
    }
    len[c] = (size_t)(w - cell[c]);
    *w = 0;
    return c + 1;
}

static long rows_in(long hid, int table)
{
    char cmd[64];
    int n = 0;
    snprintf(cmd, sizeof cmd, "COUNT %ld %d", hid, table);
    const char *r = filter_line(cmd, &n);
    return r && !strncmp(r, "+OK ", 4) ? strtol(r + 4, NULL, 10) : -1;
}

/* COUNT gives 0 for a table that is not there; STATS names it. */
static int has_docs(long hid)
{
    char cmd[64];
    int n = 0;
    snprintf(cmd, sizeof cmd, "STATS %ld 0", hid);
    const char *r = filter_line(cmd, &n), *c = r && !strncmp(r, "+OK ", 4) ? strstr(r, " cols=") : NULL;
    return c && strtol(c + 6, NULL, 10) >= CELLS;
}

typedef struct {
    long lo, hi; Buf b;
    int bad; long badrow;                                   /* 1 a row that cannot be read, 2 no memory, 3 too long */
    Kept names; int toomany;                   /* the kinds and statuses it met, by its own numbers */
} Part;
typedef struct { long hid; Span *sp; const Span *more; long nmore; Part part[PARTS]; } Job;

/* The pieces of the bodies that are longer than a line of CuttleDB, by row and part. */
static int more_of(long hid, Buf *text, Span **out, long *n)
{
    char *cell[3], *r;
    size_t len[3];
    long rows = rows_in(hid, MORE);
    *out = NULL; *n = 0;
    if (rows <= 0) return 0;
    Span *sp = malloc((size_t)rows * sizeof *sp);
    if (!sp || !(r = malloc(REPLY))) { free(sp); return -1; }
    long i = 0;
    for (; i < rows; i++) {
        if (row_cells(hid, MORE, i, r, cell, len, 3) < 3) break;
        sp[i] = (Span){ .id = strtoll(cell[0], NULL, 10), .part = strtol(cell[1], NULL, 10), .at = text->n,
                        .n = len[2] };
        if (put(text, cell[2], len[2])) break;
    }
    free(r);
    if (i < rows) { free(sp); return -1; }
    qsort(sp, (size_t)rows, sizeof *sp, by_id);
    for (i = 0; i < rows; i++) sp[i].p = text->b + sp[i].at;
    *out = sp; *n = rows;
    return 0;
}

static void part_run(void *ctx, void *reply, uint32_t item)
{
    Job *j = ctx;
    Part *t = &j->part[item];
    char *cell[CELLS];
    size_t len[CELLS];
    if (!reply) { t->bad = 2; return; }
    for (long i = t->lo; i < t->hi; i++) {
        if (row_cells(j->hid, 0, i, reply, cell, len, CELLS) < CELLS) { t->bad = 1; t->badrow = i; return; }
        int64_t id = strtoll(cell[0], NULL, 10);
        int k = kept_name(t->names.kind, &t->names.nkind, cell[2]);
        int st = kept_name(t->names.status, &t->names.nstatus, cell[6]);
        if (k < 0 || st < 0) t->toomany = 1;
        Span *s = &j->sp[i];
        *s = (Span){ .id = id, .at = t->b.n, .loc = (int32_t)strtol(cell[4], NULL, 10), .dbrow = (uint32_t)i,
                     .kind = (uint8_t)(k < 0 ? 0 : k), .status = (uint8_t)(st < 0 ? 0 : st) };
        long lo = 0, hi = j->nmore;                         /* the first piece of this row's body */
        while (lo < hi) { long m = (lo + hi) / 2; if (j->more[m].id < id) lo = m + 1; else hi = m; }
        t->bad = 2;
        if (put(&t->b, &id, 8)) return;
        for (int c = FIRST; c < CELLS; c++) {
            size_t l = len[c];
            if (c == BODY) for (long m = lo; m < j->nmore && j->more[m].id == id; m++) l += j->more[m].n;
            if (l > UINT32_MAX) { t->bad = 3; t->badrow = i; return; }
            uint32_t l32 = (uint32_t)l;
            if (put(&t->b, &l32, 4) || put(&t->b, cell[c], len[c])) return;
            if (c == BODY) for (long m = lo; m < j->nmore && j->more[m].id == id; m++)
                if (put(&t->b, j->more[m].p, j->more[m].n)) return;
        }
        t->bad = 0;
        s->n = t->b.n - s->at;
    }
}

static void *part_open(void *ctx, uint32_t worker) { (void)ctx; (void)worker; return malloc(REPLY); }
static void part_close(void *ctx, void *reply) { (void)ctx; free(reply); filter_thread_done(); }

/* The parts' names under one numbering, and each row with where its bytes are. kept->full stays 0 when there are too
 * many names: a bind then reads the rows itself, and says so. */
static void join(Job *j, int parts, Kept *kept)
{
    int ok = 1;
    for (int p = 0; p < parts; p++) {
        Part *t = &j->part[p];
        uint8_t kind[BOUND_NAMES] = { 0 }, status[BOUND_NAMES] = { 0 };
        if (t->toomany) ok = 0;
        for (int i = 0; i < t->names.nkind; i++) {
            int k = kept_name(kept->kind, &kept->nkind, t->names.kind[i]);
            if (k < 0) ok = 0; else kind[i] = (uint8_t)k;
        }
        for (int i = 0; i < t->names.nstatus; i++) {
            int k = kept_name(kept->status, &kept->nstatus, t->names.status[i]);
            if (k < 0) ok = 0; else status[i] = (uint8_t)k;
        }
        const uint8_t *b = t->b.b;
#ifdef CS_CTL_PARTSWAP                          /* a control: two threads' parts exchanged, as far as both reach */
        if (parts > 1 && p < 2 && j->part[!p].b.n >= t->b.n) b = j->part[!p].b.b;
#endif
        for (long i = t->lo; i < t->hi; i++) {
            Span *s = &j->sp[i];
            s->p = b + s->at; s->kind = kind[s->kind]; s->status = status[s->status];
        }
    }
    kept->full = ok;
}

int rows_read(long hid, uint8_t **out, size_t *on, Kept *kept, char *err, size_t errn)
{
    Buf long_text = { NULL, 0, 0 };
    Span *more = NULL;
    long rows = rows_in(hid, 0), nmore = 0;
    int rc = -1, parts = 0;
    size_t total = 0, w = 0;
    uint8_t *s = NULL;
    *out = NULL; *on = 0;
    kept_free(kept);
    if (rows < 0 || !has_docs(hid)) { snprintf(err, errn, "the database has no table of sections"); return -1; }
    Job *j = calloc(1, sizeof *j);
    snprintf(err, errn, "out of host memory");
    if (!j || !(j->sp = malloc(((size_t)rows + 1) * sizeof *j->sp))) goto end;
    if (more_of(hid, &long_text, &more, &nmore)) {
        snprintf(err, errn, "the long bodies of the database cannot be read"); goto end;
    }
    j->hid = hid; j->more = more; j->nmore = nmore;
    parts = trine_cores() < PARTS ? trine_cores() : PARTS;
    if (parts > rows / EACH) parts = (int)(rows / EACH);
    if (parts < 1) parts = 1;
#ifdef CS_CTL_PARTSWAP
    if (parts < 2 && rows > 1) parts = 2;
#endif
    for (int p = 0; p < parts; p++) { j->part[p].lo = rows * p / parts; j->part[p].hi = rows * (p + 1) / parts; }
    TrineMany job = { .open = part_open, .run = part_run, .close = part_close, .ctx = j };
    TrinePool *pool = parts > 1 ? trine_pool_create(parts) : NULL;
    trine_run_many(pool, (uint32_t)parts, &job);            /* no pool: every part on this thread */
    trine_pool_destroy(pool);
    for (int p = 0; p < parts; p++) {
        Part *t = &j->part[p];
        if (t->bad == 1) snprintf(err, errn, "row %ld of the database cannot be read", t->badrow);
        if (t->bad == 3) snprintf(err, errn, "row %ld of the database is too long", t->badrow);
        if (t->bad) goto end;
        total += t->b.n;
    }
    join(j, parts, kept);
    qsort(j->sp, (size_t)rows, sizeof *j->sp, by_id);
    if (!(s = malloc(total + 1)) || !(kept->row = malloc(((size_t)rows + 1) * sizeof *kept->row))) goto end;
    for (long i = 0; i < rows; i++) {
        const Span *x = &j->sp[i];
        if (i && x->id == x[-1].id) { snprintf(err, errn, "two rows of the database have one number"); goto end; }
        memcpy(s + w, x->p, x->n);
        w += x->n;
        kept->row[i] = (BRow){ x->id, x->loc, x->dbrow, x->kind, x->status };
    }
    kept->n = (size_t)rows;
    *out = s; *on = w; s = NULL;
    rc = 0;
end:
    for (int p = 0; j && p < parts; p++) { free(j->part[p].b.b); kept_free(&j->part[p].names); }
    if (rc) kept_free(kept);
    if (j) free(j->sp);
    free(j); free(long_text.b); free(more); free(s);
    return rc;
}
