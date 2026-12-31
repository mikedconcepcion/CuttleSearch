/* The rows of a database as the builder takes them (remake.h), read by several threads. */
#ifndef CS_READROWS_H
#define CS_READROWS_H

#include "kept.h"
#include <stddef.h>
#include <stdint.h>

/* The builder's input in *out (to free), *on bytes: per row its number (i64), then four texts, each a u32 length and
 * its bytes; numbers rising. What else a bind asks of the rows is left in *kept. 0, or -1 with the reason. */
int rows_read(long hid, uint8_t **out, size_t *on, Kept *kept, char *err, size_t errn);

#endif
