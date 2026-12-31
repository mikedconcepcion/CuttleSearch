/* The index made again from the database's own rows (remake.h). */
#include "remake.h"
#include "idxfile.h"
#include "readrows.h"
#include "stamp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Query *remake(const char *req, const Prog *prog, int jit, int workers, int slices, Made *made, char *err, size_t errn)
{
    char *e;
    long hid = strtol(req, &e, 10);
    uint8_t *rows;
    size_t n;
    if (e == req || *e || hid < 0) { snprintf(err, errn, "bad request"); return NULL; }
    Kept kept = { .full = 0 };
    if (rows_read(hid, &rows, &n, &kept, err, errn)) return NULL;
    if (workers <= 0) workers = auto_builders(rows, n);
    if (slices <= 0) slices = workers;
    if (slices > 64) slices = 64;
    Bytes idx = { NULL, 0 };
    Query *q = NULL;
    if (!build_index(rows, n, workers, slices, prog[0], prog[1], jit, 0, &idx, err, errn))
        q = query_open(prog[2], prog[3], &idx, jit, err, errn);
    if (q) {
        free(made->idx.b);
        made->idx = idx;
        made->tag = fnv64(rows, n);
        made->hid = hid;
        kept_free(&made->kept);
        made->kept = kept;
    } else { free(idx.b); kept_free(&kept); }
    free(rows);
    return q;
}

/* The rows as N left them, for the file. Too many kinds or statuses: no part, and G says that it knows no rows. */
static int rows_bound(const Kept *k, const char *stamp, Bytes *out)
{
    BBuf none = { NULL, 0, 0, 0 };
    if (!k->full) return 0;
    bound_tabs_begin(&none, 0);
    int bad = none.bad || bound_write(stamp, k->row, k->n, 0, k->kind, k->nkind, k->status, k->nstatus, &none,
                                      &out->b, &out->n);
    free(none.b);
    return bad;
}

long remake_write(char *req, const Made *made, Query *q, char *err, size_t errn)
{
    char hid[16], stamp[64], *sp = strchr(req, ' '), *snap = strchr(req, '\t');
    Bytes bound = { NULL, 0 };
    if (!sp || !snap || snap < sp || sp - req > 15) { snprintf(err, errn, "bad request"); return -1; }
    if (!made->idx.b || strtol(req, NULL, 10) != made->hid) {
        snprintf(err, errn, "no index was made of this database: an N line comes first"); return -1;
    }
    snprintf(hid, sizeof hid, "%.*s", (int)(sp - req), req);
    *snap++ = 0;
    int bad = os_stamp(snap, stamp, sizeof stamp);
        bad = bad || rows_bound(&made->kept, stamp, &bound);
    if (bad) {
        snprintf(err, errn, "the bound rows could not be written (the snapshot's stamp, or memory)");
        return -1;
    }
    int rc = idxfile_write(sp + 1, &made->idx, &bound, query_rows(q), made->tag, err, errn);
    long n = (long)(made->idx.n + bound.n);
    free(bound.b);
    return rc ? -1 : n;
}
