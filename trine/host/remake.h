/* The index made again from the database's own rows (docs/KEPT.md).
 * Table 0 of the database holds what is searched: cell 0 the row's number, cells 8 to 11 its title, section, body
 * and tags; cells 2 and 6 name its kind and status, cell 4 is a number for the reader. A body longer than a line of
 * CuttleDB goes on in table 6 (row number, part, text). Two host lines:
 *   N <handle>                 the rows are read from CuttleDB and the index is built -> N <rows>
 *   W <handle> <index file> TAB <snapshot>   that index is written, with the rows bound (bound.h) as the snapshot has
 *                              them: it was saved from <handle> after its last change -> W <bytes> */
#ifndef CS_REMAKE_H
#define CS_REMAKE_H

#include "index.h"
#include "kept.h"
#include "query.h"

/* The index last built, its rows' sum, their database, and what is known of them: no row of docs may change between N
 * and W. */
typedef struct { Bytes idx; uint64_t tag; long hid; Kept kept; } Made;

/* The new Query, or NULL with the reason; made->idx is replaced (free() it at the end). */
Query *remake(const char *req, const Prog *prog, int jit, int workers, int slices, Made *made, char *err, size_t errn);
/* The bytes written, or -1 with the reason. */
long remake_write(char *req, const Made *made, Query *q, char *err, size_t errn);

#endif
