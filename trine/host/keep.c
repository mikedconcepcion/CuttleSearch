/* The lines for a program that keeps its rows in CuttleDB beside the index (keep.h). */
#include "keep.h"
#include "filter.h"
#include <stdlib.h>
#include <string.h>

/* Cell `col` of a GET's reply, unescaped as CuttleDB escapes text. Its length, or -1; the bytes are at *out (this
 * function's buffer). */
static long cell_of(const char *reply, int rn, long col, uint8_t **out)
{
    static uint8_t *buf; static size_t cap;
    if (rn < 4 || strncmp(reply, "+OK ", 4)) return -1;
    if ((size_t)rn + 1 > cap) { cap = (size_t)rn + 1; buf = realloc(buf, cap); if (!buf) { cap = 0; return -1; } }
    long c = 0, n = 0;
    for (int i = 4; i < rn; i++) {
        char ch = reply[i];
        if (ch == '\\' && i + 1 < rn) {
            char e = reply[++i];
            if (c == col) buf[n++] = (uint8_t)(e == 'n' ? '\n' : e == 'r' ? '\r' : e);
        } else if (ch == ',') { if (++c > col) break; }
        else if (c == col) buf[n++] = (uint8_t)ch;
    }
    *out = buf;
    return c >= col ? n : -1;
}

Snip *keep_snip(Keep *k, char *err, size_t errn)
{
    if (!k->snip) k->snip = snip_open(k->prog[4], k->jit, err, errn);
    return k->snip;
}

static void snippet(Keep *k, const char *req, FILE *out)
{
    char *e, err[400] = "";
    long col = strtol(req, &e, 10);
    int dn = 0;
    const char *d = (e > req && *e == ' ' && col >= 0) ? filter_line(e + 1, &dn) : NULL;
    uint8_t *text = NULL; const uint8_t *o = NULL;
    long tn = d ? cell_of(d, dn, col, &text) : -1;
    if (tn < 0) { fputs("E bad request\n", out); return; }
    if (!k->snip) { fputs("E no phrases: a P line comes first\n", out); return; }
    long on = snip_run(k->snip, text, (size_t)tn, &o, err, sizeof err);
    if (on < 0) { fprintf(out, "E %s\n", err); return; }
    fputs("S ", out);
    for (long i = 0; i < on; i++) {
        if (o[i] == '\n') fputs("\\n", out);
        else if (o[i] == '\r') fputs("\\r", out);
        else if (o[i] == '\\') fputs("\\\\", out);
        else putc(o[i], out);
    }
    putc('\n', out);
}

int keep_line(Keep *k, char *line, size_t n, Query **q, FILE *out)
{
    char err[400] = "";
    if (n < 2 || line[1] != ' ' || !strchr("NWGPS", line[0])) return 0;
    if (line[0] == 'P') {
        char **tok; const long *pnt; const int *ppre;
        long np = keep_snip(k, err, sizeof err) ? query_phrases(*q, line + 2, n - 2, &tok, &pnt, &ppre, err, sizeof err)
                                                : -1;
        if (np < 0 || snip_phrases(k->snip, tok, pnt, ppre, np, err, sizeof err)) fprintf(out, "E %s\n", err);
        else fprintf(out, "P %ld\n", np);
    }
    else if (!filter_have()) fputs("E this build has no database\n", out);
    else if (line[0] == 'S') snippet(k, line + 2, out);
    else if (line[0] == 'G') {
        if (!k->made.kept.full && !k->part_read) {
            k->part_read = 1;
            kept_part(&k->made.kept, k->part, query_rows(*q));
        }
        kept_line(&k->made.kept, line + 2, out);
    } else {
        filter_sync(0);                                     /* the index can be made again: no wait for the disk */
        if (line[0] == 'N') {
            Query *nq = remake(line + 2, k->prog, k->jit, k->workers, k->slices, &k->made, err, sizeof err);
            if (nq) { k->part_read = 1; query_close(*q); *q = nq; fprintf(out, "N %u\n", query_rows(nq)); }
            else fprintf(out, "E %s\n", err);
        } else {
            long wn = remake_write(line + 2, &k->made, *q, err, sizeof err);
            if (wn < 0) fprintf(out, "E %s\n", err); else fprintf(out, "W %ld\n", wn);
        }
    }
    fflush(out);
    return 1;
}
