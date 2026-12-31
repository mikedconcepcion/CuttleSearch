/* What is known of the rows of docs without asking CuttleDB: each one's number, line, place in the table, kind and
 * status. N leaves them (remake.c), and an index file holds them (bound.h). Two uses:
 *   - W writes them into the index file and does not read every row a second time;
 *   - G <handle> <row number>...    a line a number: G <place> <the row as GET gives it>, or G - when it is not there.
 *     The row's own number is compared, so a table changed since is found out: that number is answered E. */
#ifndef CS_KEPT_H
#define CS_KEPT_H

#include "bound.h"
#include "index.h"
#include <stdio.h>

typedef struct {
    char *kind[BOUND_NAMES], *status[BOUND_NAMES]; int nkind, nstatus;
    BRow *row; size_t n;                    /* by row number, rising */
    int full;                               /* 0: nothing is known (too many names, no memory) */
} Kept;

void kept_free(Kept *k);
int  kept_name(char **names, int *n, const char *v);        /* v's place among them, put there if new; -1: no room */
/* From the bound part of an index file of `rows` rows. 0, or -1: it holds none, or not these. */
int  kept_part(Kept *k, const Bytes *part, uint64_t rows);
/* The line G after its two first bytes. */
void kept_line(const Kept *k, const char *req, FILE *out);

#endif
