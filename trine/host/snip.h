/* CuttleSearch: FTS5's snippet of one text, run as a Trine program (query/snip.tasm). */
#ifndef CS_SNIP_H
#define CS_SNIP_H

#include "index.h"
#include <stddef.h>
#include <stdint.h>

#define SNIP_TEXT_MAX 65400u            /* the longest text a snippet is made of, in bytes (snip.tasm says why) */

typedef struct Snip Snip;

Snip *snip_open(Prog snip, int jit, char *err, size_t errn);

/* The phrases the snippets that follow highlight: np phrases, phrase i of nt[i] tokens (tok, in order, each a C
 * string, already tokenized as the index's are), a prefix phrase where pre[i]. Returns 0, or -1 with the reason. */
int snip_phrases(Snip *s, char **tok, const long *nt, const int *pre, long np, char *err, size_t errn);

void snip_no_zero(int on);          /* a control: no zero after the text */
void snip_tri_control(int how);     /* controls: 1 no triples' table, 2 a stem of three marks one bit */

/* snippet(…, '[', ']', '…', 14) of text[0..n) -> its length, the bytes at *out (valid until the next call); -1
 * with the reason in err. */
long snip_run(Snip *s, const uint8_t *text, size_t n, const uint8_t **out, char *err, size_t errn);

/* Since it was opened: snippets made, the program's steps, the texts' bytes and tokens. */
void snip_stats(const Snip *s, uint64_t *calls, uint64_t *steps, uint64_t *bytes, uint64_t *tokens);

void snip_close(Snip *s);

#endif
