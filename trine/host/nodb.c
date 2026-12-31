/* CuttleSearch: filter.h for a build with no database (`CS_DB=none sh host/build.sh`).
 * CuttleSearch ranks text from a rows file or an index file with nothing behind it; what a database adds
 * (`filter=`, `snap:FILE`, the line D) is refused by name, in main.c. This file is the
 * whole of the seam: a second database is another file with these functions. */
#include "filter.h"
#include <stdio.h>

#ifdef NODB_CTL_HAVE            /* a control: it says there is a database; nodb_check.py must fail */
int filter_have(void) { return 1; }
#else
int filter_have(void) { return 0; }
#endif

void filter_jit(int on) { (void)on; }
void filter_sync(int on) { (void)on; }
void filter_early(void) { }
void filter_thread_done(void) { }

const char *filter_line(const char *cmd, int *n)
{
    (void)cmd; (void)n;
    return NULL;
}

int filter_line_to(const char *cmd, char *buf, int cap)
{
    (void)cmd;
    if (cap > 0) buf[0] = 0;
    return 0;
}

int filter_load(const char *path, uint8_t **rows, size_t *n, char *err, size_t errn)
{
    (void)path; (void)rows; (void)n;
    snprintf(err, errn, "this build has no database: snap:FILE needs CuttleDB (build without CS_DB=none)");
    return -1;
}

void filter_run(int hid, long k, const char *q, size_t qn, const char *raw, size_t rawn, int noparen, FilterHits *h)
{
    (void)hid; (void)k; (void)q; (void)qn; (void)raw; (void)rawn; (void)noparen;
    h->n = 0;
}
