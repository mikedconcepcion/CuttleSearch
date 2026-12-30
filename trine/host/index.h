/* CuttleSearch: rows to brain.idx in memory. The rows are cut into k slices of about equal
 * text, in order; a Trine pool's workers, each with its own image and JIT (Trine's embedding guide), take them in
 * turn (trine_run_many, Trine Phase 51) and run a builder VM on each, and the merge VM joins their partial indexes.
 * No files and no pipes. */
#ifndef INDEX_H
#define INDEX_H

#include <stddef.h>
#include <stdint.h>

typedef struct { const uint8_t *b; size_t n; } Prog;      /* a program image (.tbin), borrowed */
typedef struct { uint8_t *b; size_t n; } Bytes;            /* owned, freed with free() */

/* Rows (the builder's input: per row an i64 rowid, then 4 x (u32 length, bytes)) -> the index in *out. The rows are
 * cut into `slices` slices of about equal text, in order (at most 64); `workers` threads take them from a queue.
 * drop_last is H4's control only: the merge is fed all but the last partial index. Returns 0, or -1 with the
 * reason in err. */
int build_index(const uint8_t *rows, size_t n, int workers, int slices, Prog builder, Prog merge, int jit,
                int drop_last, Bytes *out, char *err, size_t errn);

/* The row count of a rows buffer, or -1 if it is malformed. */
long rows_count(const uint8_t *rows, size_t n);

/* How many builders, when the caller does not say (3a addendum): the physical cores, but no more than
 * one per 64 KB of text, at least 1, at most 64. */
int auto_builders(const uint8_t *rows, size_t n);

#endif
