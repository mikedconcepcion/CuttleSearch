/* CuttleSearch: 0.9's HTTP API (../../docs/API.md), as rules. A request line goes in; the
 * whole reply (status line, headers, blank line, body) comes out. No sockets here (net.c has them), so the rig can
 * test every rule directly. Where API.md is silent, the shipped 0.9 server decides. */
#ifndef API_H
#define API_H

#include "query.h"
#include <stddef.h>
#include <stdint.h>

#define CS_VERSION "1.1.0"

typedef struct {
    const char *name;                   /* "default", or the NAME of --index NAME=ROWS */
    int hid;                            /* its CuttleDB handle when it came from a snapshot; else -1 */
    Query *q;                           /* its tokenizer and find VMs */
    long nrows;                         /* rows, rowids ascending, for each hit's text */
    int64_t *id;
    const uint8_t **body;
    uint32_t *blen;
    struct Follow *follow;              /* The table it follows (follow.h), or NULL: it never changes */
} Collection;

typedef struct {
    Collection *col;                    /* col[0] is the default */
    int ncol;
    int nodecode, reverse;              /* controls C1 and C2: must fail G1 and G2 */
    int noparen, score4;                /* step 3c's controls: must fail F1 or F2 */
    int stoplong;                       /* step 3d's control: an over-long value ends the parameters, as in 0.9 */
    const char *origin;                 /* Access-Control-Allow-Origin's value, or NULL: not sent */
    int one, nodeadline;                /* controls: one connection at a time; no deadline */
} Api;

typedef struct { char *b; size_t n, cap; } Buf;

/* The rowid -> body table of a rows buffer (the builder's input), which must outlive it. Returns 0, or -1. */
int api_collection(Collection *c, const char *name, Query *q, const uint8_t *rows, size_t n);
void api_collection_free(Collection *c);

/* One request line (without its line end). too_long: the line was over 8,192 bytes. Appends the reply to out;
 * returns the status code. */
int api_reply(const Api *a, const char *line, size_t len, int too_long, Buf *out);

/* The newest index of each collection that follows a table. api_reply does it too; the sockets' loop does it when
 * nobody asks, so that an old index is not kept. */
void api_newest(const Api *a);

void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);

#endif
