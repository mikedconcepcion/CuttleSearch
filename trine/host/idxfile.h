/* CuttleSearch: the search index as a file. The index is the bytes build_index makes;
 * the file frames them so that damage is seen before anything is served:
 *   8 bytes  "CSIDX" 0 0 2 (the last byte is the version)
 *   u64      the rows of the index          u64  the bytes of the index
 *   u64      the checksum: FNV-1a (64 bits) of the index and of the header's other fields
 *   u64      FNV-1a of the rows it was built from (0: not known)
 *   u64      the bytes of the bound rows (bound.h; 0: none)
 *   the index, then the bound rows (the checksum covers both)
 * Numbers are little-endian. The checksum finds damage; it is not a signature. */
#ifndef CS_IDXFILE_H
#define CS_IDXFILE_H

#include "index.h"

uint64_t fnv64(const uint8_t *p, size_t n);

/* 0, or -1 with the reason in err. */
int idxfile_write(const char *path, const Bytes *idx, const Bytes *bound, uint64_t rows, uint64_t tag, char *err,
                  size_t errn);

/* The file's index in *idx and its bound rows in *bound (both to free; bound->n 0: none), its rows and tag.
 * check 0 is a control: the checksum is not looked at.
 * 0, or -1 with the reason: a file that is short, long, changed or of another version is refused. */
int idxfile_read(const char *path, Bytes *idx, Bytes *bound, uint64_t *rows, uint64_t *tag, int check, char *err,
                 size_t errn);

/* The same with the checksum left for later, so that it can be computed on another thread while
 * the index is loaded: idxfile_read_late checks everything but the sum and fills *late; idxfile_sum_ok(late) is
 * 1 when the sum holds (idx and bound must still be there). Nothing may be answered before it is asked. */
typedef struct { uint8_t head[48]; const Bytes *idx, *bound; } IdxSum;
int idxfile_read_late(const char *path, Bytes *idx, Bytes *bound, uint64_t *rows, uint64_t *tag, IdxSum *late,
                      char *err, size_t errn);
int idxfile_sum_ok(const IdxSum *late);

#endif
