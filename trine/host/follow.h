/* An index that follows a table of a running CuttleDB. Two threads a table: one listens for changes and never waits
 * for anything else, one reads the table and builds. The thread that answers searches takes the newest index before
 * the next search, and waits for neither. */
#ifndef FOLLOW_H
#define FOLLOW_H

#include "api.h"

typedef struct Follow Follow;

int follow_is(const char *path);                        /* `cuttledb:...` names a table, not a file */

/* Connects (ten seconds of trying), makes the first index and starts following. prog: the build, merge, qtok and find
 * programs. workers, slices: as at the start, 0 to choose. NULL with the reason in err. */
Follow *follow_start(const char *name, const char *path, const Prog *prog, int jit, int workers, int slices,
                     const char *control, char *err, size_t errn);

void follow_take(Follow *f, Collection *c);             /* the newest index into *c, when there is a newer one */
const char *follow_state(Follow *f);                    /* "live", "offline", "missing" or "failed" */

#endif
