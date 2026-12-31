/* CuttleSearch: see bound.h. */
#include "bound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t MAGIC[8] = { 'C', 'S', 'B', 'N', 'D', 0, 0, 2 };

static uint64_t get(const uint8_t *p, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}
static void put(uint8_t *p, uint64_t v, int bytes) { for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> (8 * i)); }

static int fail(char *err, size_t errn, const char *why)
{
    snprintf(err, errn, "the index file's bound rows %s", why);
    return -1;
}

/* A counted name at b[*at] into out (255 bytes and a NUL at most); no NUL byte inside it. */
static int name_in(const uint8_t *b, size_t n, size_t *at, char *out, size_t cap)
{
    if (*at >= n) return -1;
    size_t len = b[*at];
    if (len >= cap || n - *at - 1 < len || memchr(b + *at + 1, 0, len)) return -1;
    memcpy(out, b + *at + 1, len);
    out[len] = 0;
    *at += 1 + len;
    return 0;
}

int bound_read(const uint8_t *b, size_t n, Bound *bd, char *err, size_t errn)
{
    size_t at = 8;
    memset(bd, 0, sizeof *bd);
    if (n < 8 || memcmp(b, MAGIC, 7)) return fail(err, errn, "are not bound rows");
    if (b[7] != MAGIC[7]) return fail(err, errn, "are of a version this host does not read");
    if (name_in(b, n, &at, bd->stamp, sizeof bd->stamp)) return fail(err, errn, "have no stamp");
    if (n - at < 24) return fail(err, errn, "are shorter than their header");
    bd->nrow = get(b + at, 8); bd->ndocs = (int64_t)get(b + at + 8, 8);
    uint64_t nk = get(b + at + 16, 4), ns = get(b + at + 20, 4);
    at += 24;
    if (nk > BOUND_NAMES || ns > BOUND_NAMES) return fail(err, errn, "name too many kinds or statuses");
    bd->nkind = (int)nk; bd->nstatus = (int)ns;
    for (int i = 0; i < bd->nkind; i++) {
        if (name_in(b, n, &at, bd->kind[i], sizeof bd->kind[i])) return fail(err, errn, "end inside a kind's name");
        for (int j = 0; j < i; j++) if (!strcmp(bd->kind[j], bd->kind[i])) return fail(err, errn, "name a kind twice");
    }
    for (int i = 0; i < bd->nstatus; i++) {
        if (name_in(b, n, &at, bd->status[i], sizeof bd->status[i])) return fail(err, errn, "end inside a status");
        for (int j = 0; j < i; j++)
            if (!strcmp(bd->status[j], bd->status[i])) return fail(err, errn, "name a status twice");
    }
    if (at >= n || b[at] > BOUND_TABS) return fail(err, errn, "end before their tables, or name too many");
    bd->ntab = b[at++];
    for (int t = 0; t < bd->ntab; t++) {
        if (n - at < 6) return fail(err, errn, "end inside a table's header");
        BTab *tb = &bd->tab[t];
        *tb = (BTab){ b[at], b[at + 1], (uint32_t)get(b + at + 2, 4), b + at + 6 };
        at += 6;
        if (!tb->cells || tb->cells > BOUND_CELLS || (t && tb->table <= bd->tab[t - 1].table))
            return fail(err, errn, "have a table out of order, or one of no cells or too many");
        if (tb->rows > (n - at) / (5u * tb->cells)) return fail(err, errn, "have a table longer than the part");
        for (uint64_t c = (uint64_t)tb->rows * tb->cells; c; c--) {
            if (n - at < 5) return fail(err, errn, "end inside a table");
            uint64_t len = get(b + at, 4);
            if (len > n - at - 5 || b[at + 4 + len] || memchr(b + at + 4, 0, (size_t)len))
                return fail(err, errn, "have a cell that runs past the part, or is not closed");
            at += 5 + (size_t)len;
        }
    }
    if (bd->nrow > (n - at) / BOUND_ROW || bd->nrow * BOUND_ROW != n - at)
        return fail(err, errn, "are not as long as their header says");
    bd->rows = b + at;
    return 0;
}

const BTab *bound_tab(const Bound *bd, int table)
{
    for (int t = 0; t < bd->ntab; t++) if (bd->tab[t].table == table) return &bd->tab[t];
    return NULL;
}

const uint8_t *bound_cells(const uint8_t *p, int cells, char **c)
{
    for (int i = 0; i < cells; i++) {
        c[i] = (char *)(uintptr_t)(p + 4);
        p += 5 + (size_t)get(p, 4);
    }
    return p;
}

static uint8_t *room(BBuf *o, size_t more)
{
    if (o->bad) return NULL;
    if (o->n + more > o->cap) {
        size_t cap = o->cap ? o->cap : 4096;
        while (cap < o->n + more) cap *= 2;
        uint8_t *b = realloc(o->b, cap);
        if (!b) { o->bad = 1; return NULL; }
        o->b = b; o->cap = cap;
    }
    o->n += more;
    return o->b + o->n - more;
}

void bound_tabs_begin(BBuf *o, int ntab)
{
    *o = (BBuf){ NULL, 0, 0, ntab < 0 || ntab > BOUND_TABS };
    uint8_t *p = room(o, 1);
    if (p) *p = (uint8_t)ntab;
}

void bound_tab_add(BBuf *o, int table, int cells, uint32_t rows)
{
    if (table < 0 || table > 255 || cells < 1 || cells > BOUND_CELLS) o->bad = 1;
    uint8_t *p = room(o, 6);
    if (p) { p[0] = (uint8_t)table; p[1] = (uint8_t)cells; put(p + 2, rows, 4); }
}

void bound_cell_add(BBuf *o, const char *s)
{
    size_t len = strlen(s);
    if (len > 0x7FFFFFFFu) o->bad = 1;
    uint8_t *p = room(o, 5 + len);
    if (p) { put(p, len, 4); memcpy(p + 4, s, len + 1); }
}

void bound_row(const Bound *bd, uint64_t i, BRow *r)
{
    const uint8_t *p = bd->rows + i * BOUND_ROW;
    r->rowid = (int64_t)get(p, 8); r->loc = (int32_t)get(p + 8, 4); r->dbrow = (uint32_t)get(p + 12, 4);
    r->kind = p[16]; r->status = p[17];
}

int bound_check(const Bound *bd, uint64_t rows, char *err, size_t errn)
{
    static const uint8_t need[3][2] = { { 1, 3 }, { 3, 2 }, { 5, 2 } };     /* files, pagefresh, the thesaurus */
    if (bd->nrow != rows) return fail(err, errn, "are not as many as the index's");
    for (int i = 0; bd->ntab && i < 3; i++) {
        const BTab *t = bound_tab(bd, need[i][0]);
        if (!t || t->cells != need[i][1]) return fail(err, errn, "do not hold the tables the bind reads");
    }
    uint8_t *seen = calloc((size_t)(bd->nrow / 8) + 1, 1);
    if (!seen) return fail(err, errn, "do not fit in memory");
    const char *why = NULL;
    int64_t last = 0;
    for (uint64_t i = 0; i < bd->nrow && !why; i++) {
        BRow r;
        bound_row(bd, i, &r);
        if (i && r.rowid <= last) why = "are not in the order of their ids";
        else if (r.dbrow >= bd->nrow || (seen[r.dbrow / 8] >> (r.dbrow % 8) & 1u)) why = "name a place in docs twice";
        else if (r.kind >= bd->nkind || r.status >= bd->nstatus) why = "name a kind or a status outside their list";
        if (!why) seen[r.dbrow / 8] |= (uint8_t)(1u << (r.dbrow % 8));
        last = r.rowid;
    }
    free(seen);
    return why ? fail(err, errn, why) : 0;
}

int bound_write(const char *stamp, const BRow *row, uint64_t nrow, int64_t ndocs, char *const *kind, int nkind,
                char *const *status, int nstatus, const BBuf *tabs, uint8_t **out, size_t *n)
{
    size_t need = 8 + 1 + strlen(stamp) + 24 + (size_t)nrow * BOUND_ROW + tabs->n, at = 8;
    if (strlen(stamp) > 63 || nkind > BOUND_NAMES || nstatus > BOUND_NAMES || tabs->bad || !tabs->n) return -1;
    for (int i = 0; i < nkind + nstatus; i++) {
        size_t len = strlen(i < nkind ? kind[i] : status[i - nkind]);
        if (len > 255) return -1;
        need += 1 + len;
    }
    uint8_t *b = malloc(need + 1);
    if (!b) return -1;
    memcpy(b, MAGIC, 8);
    b[at++] = (uint8_t)strlen(stamp);
    memcpy(b + at, stamp, strlen(stamp)); at += strlen(stamp);
    put(b + at, nrow, 8); put(b + at + 8, (uint64_t)ndocs, 8);
    put(b + at + 16, (uint64_t)nkind, 4); put(b + at + 20, (uint64_t)nstatus, 4);
    at += 24;
    for (int i = 0; i < nkind + nstatus; i++) {
        const char *s = i < nkind ? kind[i] : status[i - nkind];
        b[at++] = (uint8_t)strlen(s);
        memcpy(b + at, s, strlen(s)); at += strlen(s);
    }
    memcpy(b + at, tabs->b, tabs->n); at += tabs->n;
    for (uint64_t i = 0; i < nrow; i++, at += BOUND_ROW) {
        put(b + at, (uint64_t)row[i].rowid, 8); put(b + at + 8, (uint32_t)row[i].loc, 4);
        put(b + at + 12, row[i].dbrow, 4);
        b[at + 16] = row[i].kind; b[at + 17] = row[i].status;
    }
    *out = b; *n = at;
    return 0;
}
