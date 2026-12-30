/* CuttleSearch: the index's bytes checked before anything is read from them. The index
 * (brainidx.h's "brain.idx", what build_index makes and an index file frames) is
 *   "BRAINIX1", u32 rows, u32 terms, 8 bytes, u64 postings
 *   each row: i64 its id, u32 its tokens
 *   each term, in rising order: u32 n, n bytes, u64 its first posting, u32 how many
 *   each posting: u64 = row << 32 | column << 24 | place
 * idx_check walks all of it as idx_load will, and calls no engine: 0, or -1 with the reason in *why (counts that
 * do not fit the bytes, a term past the end or out of order, postings outside the postings, a posting naming a
 * row the index does not hold or a column over 3). A file may come from elsewhere; its checksum only finds
 * damage. */
#ifndef CS_IDXCHECK_H
#define CS_IDXCHECK_H

#include <stddef.h>
#include <stdint.h>

int idx_check(const uint8_t *f, size_t n, const char **why);

#endif
