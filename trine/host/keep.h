/* The lines for a program that keeps its rows in CuttleDB beside the index (docs/KEPT.md):
 *   N <handle>                 the index made again from the database's rows (remake.h) -> N <rows>
 *   W <handle> <index file> TAB <snapshot>   that index saved (remake.h) -> W <bytes>
 *   G <handle> <row number>...               rows by their numbers (kept.h) -> a line a number
 *   P <match>                  the phrases the snippets that follow mark -> P <phrases>
 *   S <cell> <line>            the snippet of that cell of the row a CuttleDB GET line returns (snip.h) -> S <snippet>,
 *                              its line ends and backslashes escaped */
#ifndef CS_KEEP_H
#define CS_KEEP_H

#include "index.h"
#include "query.h"
#include "remake.h"
#include "snip.h"
#include <stdio.h>

typedef struct {
    const Prog *prog; int jit, workers, slices;     /* prog: main.c's NAMES */
    Snip *snip;                                     /* opened at the first line that needs it (keep_snip) */
    Made made;                                      /* .hid -1: no index made yet */
    Bytes *part; int part_read;                     /* an index file's rows, read at the first line G */
} Keep;

/* The snippets' program, or NULL with the reason. */
Snip *keep_snip(Keep *k, char *err, size_t errn);
/* One of these lines, n bytes long, answered on out: 1. Another line: 0. N puts the new index in *q. */
int keep_line(Keep *k, char *line, size_t n, Query **q, FILE *out);

#endif
