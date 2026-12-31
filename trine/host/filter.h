/* CuttleSearch: `filter=`, answered by CuttleDB on Trine in this process (its library,
 * libcuttledb.a, and cdb.h: CuttleDB's EMBED1.md). The rules are 0.9's, from its engine's OP_DB_BSEARCH
 * (OctoASM src/vm/interp.c) and its server. */
#ifndef FILTER_H
#define FILTER_H

#include <stddef.h>
#include <stdint.h>

#define FILTER_MAX 100                  /* k's largest value (API.md) */

typedef struct {
    long n;                             /* hits */
    long id[FILTER_MAX];                /* the row's slot in the table */
    char score[FILTER_MAX][24];         /* BSEARCH's text, unchanged */
} FilterHits;

/* Loads a CuttleDB snapshot into CuttleDB (started at the first call). Returns its handle, and in *rows the
 * builder's input made from table 0: per row its slot as the rowid and column 0 as the body (empty when column 0
 * is not a string; no rows when there is no table). -1 with the reason in err. *rows is freed with free(). */
int filter_load(const char *path, uint8_t **rows, size_t *n, char *err, size_t errn);

/* raw: `filter`'s value as the request line has it (cut at 1,025 bytes by the caller). q: the decoded query text,
 * or qn 0 for a filter alone. A filter CuttleDB refuses gives no hits. noparen is a control: it must fail F1/F2. */
/* Step 4a-1: one command line to CuttleDB in this process (started at the first call). Returns the
 * reply without its line end and its length in *n; NULL when CuttleDB did not start. The text is this module's
 * buffer and lasts until the next call. */
const char *filter_line(const char *cmd, int *n);
/* The same into the caller's buffer, so that several threads may ask at once; after the first line only. The length. */
int filter_line_to(const char *cmd, char *buf, int cap);
/* Step 4a-4d-2: CuttleDB's engine compiled (1, as always before) or interpreted, said before its first use:
 * compiling it takes longer than one find's work in it. */
void filter_jit(int on);
/* 0: CuttleDB's saves do not wait for the disk (cdb_snapshot_sync), for an index that can be made again. */
void filter_sync(int on);
/* CuttleDB started now, not at its first line; its engine is compiled on a thread of its own, and lines are
 * interpreted until it is there (cdb_compile_late): for a small index and a program that ends soon. */
void filter_early(void);
/* A thread that used CuttleDB and will not again hands its context to the next that does (cdb_thread_done). */
void filter_thread_done(void);

/* 1 when this build has a database behind these functions (filter.c), 0 when it has none (nodb.c). */
int filter_have(void);

void filter_run(int hid, long k, const char *q, size_t qn, const char *raw, size_t rawn, int noparen, FilterHits *h);

#endif
