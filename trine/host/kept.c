/* The rows of docs known without asking CuttleDB (kept.h). */
#include "kept.h"
#include "filter.h"
#include <stdlib.h>
#include <string.h>

void kept_free(Kept *k)
{
    for (int i = 0; i < k->nkind; i++) free(k->kind[i]);
    for (int i = 0; i < k->nstatus; i++) free(k->status[i]);
    free(k->row);
    memset(k, 0, sizeof *k);
}

int kept_name(char **names, int *n, const char *v)
{
    for (int i = 0; i < *n; i++) if (!strcmp(names[i], v)) return i;
    if (*n == BOUND_NAMES) return -1;
    names[*n] = strdup(v);
    return names[*n] ? (*n)++ : -1;
}

int kept_part(Kept *k, const Bytes *part, uint64_t rows)
{
    char err[200];
    kept_free(k);
    Bound *bd = part->n ? malloc(sizeof *bd) : NULL;
    if (!bd) return -1;
    if (!bound_read(part->b, part->n, bd, err, sizeof err) && !bound_check(bd, rows, err, sizeof err) &&
        (k->row = malloc((size_t)(rows + 1) * sizeof *k->row))) {
        for (uint64_t i = 0; i < rows; i++) bound_row(bd, i, &k->row[i]);
        k->n = (size_t)rows;
        k->full = 1;
    }
    free(bd);
    return k->full ? 0 : -1;
}

static const BRow *row_of(const Kept *k, int64_t id)
{
    size_t lo = 0, hi = k->n;
    while (lo < hi) { size_t m = (lo + hi) / 2; if (k->row[m].rowid < id) lo = m + 1; else hi = m; }
    return lo < k->n && k->row[lo].rowid == id ? &k->row[lo] : NULL;
}

void kept_line(const Kept *k, const char *req, FILE *out)
{
    char *e, cmd[64];
    long hid = strtol(req, &e, 10);
    if (e == req || hid < 0) { fprintf(out, "E bad request\n"); return; }
    for (const char *p = e; ; p = e) {
        long long id = strtoll(p, &e, 10);
        if (e == p) break;
        const BRow *r = k->full ? row_of(k, id) : NULL;
        if (!r) { fprintf(out, k->full ? "G -\n" : "E the rows are not known\n"); continue; }
        int n = 0;
#ifdef CS_CTL_BESIDE                            /* a control: the row beside the right one, and not compared */
        snprintf(cmd, sizeof cmd, "GET %ld 0 %u", hid, r->dbrow ? r->dbrow - 1 : r->dbrow + 1);
#else
        snprintf(cmd, sizeof cmd, "GET %ld 0 %u", hid, r->dbrow);
#endif
        const char *d = filter_line(cmd, &n);
        int right = d && n > 4 && !strncmp(d, "+OK ", 4) && strtoll(d + 4, NULL, 10) == id;
#ifdef CS_CTL_BESIDE
        right = 1;
#endif
        if (right) fprintf(out, "G %u %s\n", r->dbrow, d + 4);
        else fprintf(out, "E the rows were changed since\n");
    }
}
