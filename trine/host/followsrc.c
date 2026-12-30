/* A table of a running CuttleDB, read as rows (followsrc.h). */
#include "followsrc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEXT_CAP_B ((size_t)128 << 20)  /* no index holds this much text: nothing more is read */
#define PAGE_ROWS  2000
#define MAX_NUMBER 4096                 /* table numbers tried */

static const char *const KEYS[C_ALL] = { "id", "title", "section", "body", "tags" };

static int fail(char *err, size_t errn, int what, const char *a, const char *b)
{
    snprintf(err, errn, "%s%s", a, b);
    return what;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int same(const char *a, const char *b)           /* CuttleDB's names: small and capital letters are one */
{
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) { a++; b++; }
    return !*a && !*b;
}

static int hexv(char c)
{
    c = (char)lower(c);
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static int name_ok(const char *s)       /* CuttleDB's own rule for names: letters, digits and _, 63 at most */
{
    size_t n = strlen(s);
    if (!n || n > 63) return 0;
    for (; *s; s++) if (!((*s >= '0' && *s <= '9') || (lower(*s) >= 'a' && lower(*s) <= 'z') || *s == '_')) return 0;
    return 1;
}

static int unpercent(char *s)           /* %XX in place; -1: a control byte, which would end the statement's line */
{
    char *o = s;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (c == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) { c = hexv(s[1]) * 16 + hexv(s[2]); s += 2; }
        if (c < 0x20) return -1;
        *o++ = (char)c;
    }
    *o = 0;
    return 0;
}

int source_parse(Source *s, const char *path, char *err, size_t errn)
{
    memset(s, 0, sizeof *s);
    s->number = -1; s->page = PAGE_ROWS;
    size_t n = strlen(path);
    if (!(s->text = malloc(n + 1))) return fail(err, errn, -1, "out of host memory", "");
    memcpy(s->text, path, n + 1);
    char *p = s->text + strlen("cuttledb:"), *q = strchr(p, '?'), *t, *c;
    if (q) *q++ = 0;
    if (!(t = strchr(p, '/')) || (*t++ = 0, !(c = strrchr(p, ':'))) || c == p || !c[1] || !name_ok(t))
        return fail(err, errn, -1, "cuttledb:HOST:PORT/TABLE is wanted, not ", path);
    *c++ = 0;
    if (strspn(c, "0123456789") != strlen(c)) return fail(err, errn, -1, "not a port: ", c);
    s->host = p; s->port = c; s->table = t;
    s->token = getenv("CUTTLEDB_TOKEN");
    for (const char *k = s->token; k && *k; k++) if ((unsigned char)*k <= ' ')
        return fail(err, errn, -1, "CUTTLEDB_TOKEN holds a space or a control byte", "");
    while (q && *q) {
        char *v = strchr(q, '='), *next = strchr(q, '&');
        if (next) *next++ = 0;
        if (!v || (next && v > next)) return fail(err, errn, -1, "KEY=VALUE is wanted after ?, not ", q);
        *v++ = 0;
        if (unpercent(v)) return fail(err, errn, -1, "a control byte in the value of ", q);
        int k = 0;
        while (k < C_ALL && strcmp(q, KEYS[k])) k++;
        if (k < C_ALL) {
            if (!name_ok(v)) return fail(err, errn, -1, "not a column's name: ", v);
            s->want[k] = v;
        } else if (!strcmp(q, "db") && *v && strlen(v) < 6 && strspn(v, "0123456789") == strlen(v)) s->db = atoi(v);
        else if (!strcmp(q, "where") && *v) s->where = v;
        else return fail(err, errn, -1, "after ? come db=NUMBER, id, title, section, body, tags and where, not ", q);
        q = next;
    }
    return 0;
}

static int offline(Source *s, char *err, size_t errn)
{
    wire_close(s->w);
    s->w = NULL;
    return fail(err, errn, F_OFFLINE, "the connection to CuttleDB is gone", "");
}

int source_connect(Source *s, char *err, size_t errn)
{
    if (!s->w) s->w = wire_open(s->host, s->port, s->token, err, errn);
    return s->w ? F_LIVE : F_OFFLINE;
}

/* A statement's answer, past its `+OK `. */
static int ask(Source *s, const char *sql, Cells *c, char *err, size_t errn)
{
    char *line = malloc(strlen(sql) * 2 + 32), *a;
    if (!line) return fail(err, errn, F_FAILED, "out of host memory", "");
    char *o = line + sprintf(line, "SQL %d ", s->db);
    for (const char *p = sql; *p; p++) { if (*p == '\\') *o++ = '\\'; *o++ = *p; }       /* the wire's own escape */
    *o = 0;
    long n = wire_ask(s->w, line, &a);
    free(line);
    if (n < 0) return offline(s, err, errn);
    if (n >= 5 && !memcmp(a, "+OK [", 5)) { c->p = a + 5; c->end = a + n; return F_LIVE; }
    int gone = strstr(a, "no such handle") || strstr(a, "no such table") || strstr(a, "no such column");
    return fail(err, errn, gone ? F_MISSING : F_FAILED, "CuttleDB answers: ", a);
}

/* A name's end in a `name:type` cell: the type, and the name is cut there. */
static int typed(Cell *h)
{
    size_t i = h->n;
    while (i && h->s[i - 1] != ':') i--;
    if (!i) return -1;
    int t = atoi(h->s + i);
    h->s[i - 1] = 0;
    return t;
}

/* SHOW TABLES: every name and a comma after it, as one text; *at: how many come before ours, or -1. */
static int names(Source *s, char **all, int *at, char *err, size_t errn)
{
    Cells c;
    Cell x;
    int r = ask(s, "SHOW TABLES", &c, err, errn), m, i = 0;
    if (r) return r;
    char *b = malloc((size_t)(c.end - c.p) + 2);
    size_t n = 0;
    if (!b) return fail(err, errn, F_FAILED, "out of host memory", "");
    *at = -1;
    while ((m = cell_next(&c, &x)) == ',') { }                      /* the header */
    while (m == ';') {
        if ((m = cell_next(&c, &x)) != ',') break;
        x.s[x.n] = 0;
        if (same(x.s, s->table)) *at = i;
        memcpy(b + n, x.s, x.n); n += x.n; b[n++] = ',';
        i++;
        m = cell_next(&c, &x);
    }
    b[n] = 0;
    *all = b;
    return F_LIVE;
}

/* Is there a table of this number? No command says so outright: a condition on one of its first columns is taken, as a
 * number's or as a text's, or none is. */
static int exists(Source *s, int number)        /* 1, 0, or -1: the connection is gone */
{
    char line[80], *a;
    for (int i = 0; i < 8; i++) {
        snprintf(line, sizeof line, "BSEARCH %d %d 1 (%d=%s)", s->db, number, i / 2, i & 1 ? "\"\"" : "1");
        long n = wire_ask(s->w, line, &a);
        if (n < 0) return -1;
        if (n >= 3 && !memcmp(a, "+OK", 3)) return 1;
    }
    return 0;
}

/* SUB takes a table's number, SHOW TABLES gives names in the numbers' order, and a dropped table leaves a hole.
 * s->number stays -1 when tables came or went meanwhile. all is kept or freed. */
static int map(Source *s, char *all, int at, char *err, size_t errn)
{
    char *again = NULL;
    int at2, r;
    s->number = -1;
    free(s->names); s->names = all;
    for (int t = 0, live = 0; t < MAX_NUMBER && s->number < 0; t++) {
        int e = exists(s, t);
        if (e < 0) return offline(s, err, errn);
        if (e && live++ == at) s->number = t;
    }
    if ((r = names(s, &again, &at2, err, errn))) return r;
    if (strcmp(all, again)) s->number = -1;
    free(again);
    return F_LIVE;
}

static int quoted(char *b, size_t n, const char *before, const char *name, const char *after)
{
    return snprintf(b, n, "%s\"%s\"%s", before, name, after);
}

/* How many rows, and the largest id, in one text. */
static int mark(Source *s, const char *id, char *out, size_t outn, char *err, size_t errn)
{
    char sql[256];
    Cells c;
    int k = quoted(sql, sizeof sql, "SELECT COUNT(*), MAX(", id, ")");
    quoted(sql + k, sizeof sql - (size_t)k, " FROM ", s->table, "");
    int r = ask(s, sql, &c, err, errn);
    if (r) return r;
    const char *v = memchr(c.p, ';', (size_t)(c.end - c.p));
    snprintf(out, outn, "%s", v ? v : "");
    return F_LIVE;
}

typedef struct { char name[C_ALL][64]; } Columns;

/* The columns: those asked for, or those of the usual names; the body may be `text`, or the only TEXT column left. */
static int columns(Source *s, Columns *k, char *err, size_t errn)
{
    char sql[128];
    Cells c;
    Cell x;
    int m, r, texts = 0, left = 0, place = 0, idtype = -1, istext[C_ALL] = { 0 };
    char only[64] = "", plain[64] = "";
    memset(k, 0, sizeof *k);
    quoted(sql, sizeof sql, "SELECT * FROM ", s->table, " LIMIT 0");
    if ((r = ask(s, sql, &c, err, errn))) return r;
    do {
        m = cell_next(&c, &x);
        if (m != ',' && m != ';' && m != ']') return fail(err, errn, F_FAILED, "CuttleDB's answer is not whole", "");
        x.s[x.n] = 0;
        int type = typed(&x), took = 0;
        if (strlen(x.s) > 63) { place++; continue; }
        for (int i = 0; i < C_ALL; i++) {
            if (!same(x.s, s->want[i] ? s->want[i] : KEYS[i])) continue;
            if (i == C_ID) { idtype = type; s->idcol = place; }
            else if (type != 2 && !s->want[i]) continue;            /* a `tags` that is a number is not the tags */
            istext[i] = type == 2;
            snprintf(k->name[i], sizeof k->name[i], "%s", x.s);
            took = 1;
        }
        if (type == 2 && same(x.s, "text")) snprintf(plain, sizeof plain, "%s", x.s);
        if (type == 2 && !took) { left++; snprintf(only, sizeof only, "%s", x.s); }
        texts += type == 2;
        place++;
    } while (m == ',');
    for (int i = 0; i < C_ALL; i++) if (s->want[i] && !k->name[i][0])
        return fail(err, errn, F_MISSING, "the table has no column ", s->want[i]);
    if (!k->name[C_ID][0]) return fail(err, errn, F_MISSING, "the table has no column `id`: name one with ?id=", "");
    if (idtype) return fail(err, errn, F_FAILED, "the ids must be whole numbers, not as in ", k->name[C_ID]);
    if (!k->name[C_BODY][0]) {
        const char *b = *plain ? plain : left == 1 ? only : "";
        if (!*b) return fail(err, errn, F_MISSING, texts ? "which column is the text? Name it with ?body="
                                                         : "the table has no TEXT column", "");
        snprintf(k->name[C_BODY], sizeof k->name[C_BODY], "%s", b);
        istext[C_BODY] = 1;
    }
    for (int i = C_TITLE; i < C_ALL; i++) if (k->name[i][0] && !istext[i])
        return fail(err, errn, F_FAILED, "not a TEXT column: ", k->name[i]);
    return F_LIVE;
}

int source_look(Source *s, int *changed, char *err, size_t errn)
{
    char *all, *a, now[128] = "", line[64];
    int at, r;
    *changed = 0;
    if ((r = names(s, &all, &at, err, errn))) { *changed = 1; return r; }
    int moved = !s->names || strcmp(all, s->names);
    free(all);
    *changed = moved;
    if (moved || at < 0) return F_LIVE;
    snprintf(line, sizeof line, "MAX %d %d %d", s->db, s->number, s->idcol);
    long n = wire_ask(s->w, line, &a);
    if (n < 0) return offline(s, err, errn);
    if (n < 3 || memcmp(a, "+OK", 3)) { free(s->names); s->names = NULL; *changed = 1; return F_LIVE; }
    if (mark(s, s->want[C_ID] ? s->want[C_ID] : KEYS[C_ID], now, sizeof now, err, errn) == F_OFFLINE) return F_OFFLINE;
    *changed = strcmp(now, s->mark) != 0;
    return F_LIVE;
}

typedef struct { uint8_t *b; size_t n, cap; } Out;
static int put(Out *o, const void *p, size_t n)
{
    if (o->cap - o->n < n) {
        size_t cap = o->cap ? o->cap : 65536;
        while (cap - o->n < n) cap *= 2;
        uint8_t *b = realloc(o->b, cap);
        if (!b) return -1;
        o->b = b; o->cap = cap;
    }
    memcpy(o->b + o->n, p, n);
    o->n += n;
    return 0;
}

/* One page into o. *last: the last id read, -1 before the first. Pages overlap by a row, so that an id that is there
 * twice shows also where two pages meet. *got: the page's rows. */
static int page(Source *s, const Columns *k, Out *o, int64_t *last, long *got, char *err, size_t errn)
{
    size_t need = 1024 + (s->where ? strlen(s->where) : 0), n = 0;
    char *sql = malloc(need);
    Cells c;
    Cell x;
    int m, cols = 0;
    if (!sql) return fail(err, errn, F_FAILED, "out of host memory", "");
    for (int i = 0; i < C_ALL; i++) if (k->name[i][0])
        n += (size_t)quoted(sql + n, need - n, cols++ ? ", " : "SELECT ", k->name[i], "");
    n += (size_t)quoted(sql + n, need - n, " FROM ", s->table, "");
    if (s->where) n += (size_t)snprintf(sql + n, need - n, " WHERE (%s)", s->where);
    if (*last >= 0) {
        n += (size_t)quoted(sql + n, need - n, s->where ? " AND " : " WHERE ", k->name[C_ID], " >= ");
        n += (size_t)snprintf(sql + n, need - n, "%lld", (long long)*last);
    }
    n += (size_t)quoted(sql + n, need - n, " ORDER BY ", k->name[C_ID], "");
    snprintf(sql + n, need - n, " LIMIT %ld", s->page);
    int r = ask(s, sql, &c, err, errn);
    free(sql);
    *got = 0;
    if (r) return r;
    while ((m = cell_next(&c, &x)) == ',') { }                      /* the header */
    int64_t from = *last;
    while (m == ';') {
        static const uint8_t none[4];
        size_t start = o->n;
        m = cell_next(&c, &x);
        if (m == 'E') return F_FAILED;
        if (m != ',') break;                                        /* the body, at least, comes after the id */
        x.s[x.n] = 0;
        int64_t id = strtoll(x.s, NULL, 10);
        if (x.null || id < 0)
            return fail(err, errn, F_FAILED, "every row needs a whole number from 0 up in ", k->name[C_ID]);
        int again = !*got && id == from;
        if (!again && id <= *last) {
            char t[32];
            snprintf(t, sizeof t, "%lld", (long long)id);
            return fail(err, errn, F_FAILED, "two rows have the id ", t);
        }
        int bad = put(o, &id, 8);
        for (int i = C_TITLE; i < C_ALL; i++) {
            if (!k->name[i][0]) { bad |= put(o, none, 4); continue; }
            if (m != ',') return fail(err, errn, F_FAILED, "CuttleDB's answer is not whole", "");
            if ((m = cell_next(&c, &x)) == 'E') return F_FAILED;
            uint32_t len = x.null ? 0 : (uint32_t)x.n;
            bad |= put(o, &len, 4) | put(o, x.s, len);
        }
        if (bad) return fail(err, errn, F_FAILED, "out of host memory", "");
        if (again) o->n = start;
        *last = id;
        ++*got;
    }
    if (m != ']') return fail(err, errn, F_FAILED, "CuttleDB's answer is not whole", "");
    return F_LIVE;
}

int source_read(Source *s, uint8_t **rows, size_t *n, char *err, size_t errn)
{
    Columns k;
    char *all;
    int at, r;
    *rows = NULL; *n = 0;
    for (int tries = 0; ; tries++) {
        if ((r = names(s, &all, &at, err, errn))) return r;
        if (at < 0) {
            free(s->names); s->names = all; s->number = -1;
            return fail(err, errn, F_MISSING, "CuttleDB has no table ", s->table);
        }
        if (s->names && s->number >= 0 && !strcmp(all, s->names)) { free(all); break; }
        if (tries == 20) {
            free(all);
            return fail(err, errn, F_FAILED, "the database's tables do not stop changing", "");
        }
        if ((r = map(s, all, at, err, errn))) return r;
    }
    if ((r = columns(s, &k, err, errn)) || (r = mark(s, k.name[C_ID], s->mark, sizeof s->mark, err, errn))) return r;
    Out o = { 0 };
    int64_t last = -1;
    for (long got = s->page; got == s->page; ) {
        size_t before = o.n;
        int64_t was = last;
        *err = 0;
        r = page(s, &k, &o, &last, &got, err, errn);
        if (r == F_FAILED && s->page > 2 && (!*err || strstr(err, "memory"))) {     /* too much for one answer */
            s->page = s->page / 4 < 2 ? 2 : s->page / 4;
            o.n = before; last = was; got = s->page;
            continue;
        }
        if (r == F_FAILED && !*err) snprintf(err, errn, "CuttleDB broke its answer off");
        if (!r && o.n > TEXT_CAP_B) r = fail(err, errn, F_FAILED, "too much text for one collection, about 3 million "
                                             "words is the most", "");
        if (r) { free(o.b); return r; }
    }
    if (!o.b && !(o.b = malloc(1))) return fail(err, errn, F_FAILED, "out of host memory", "");
    *rows = o.b; *n = o.n;
    return F_LIVE;
}
