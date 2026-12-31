/* Copied 2026-12-11 from Trine's workhorse 6 (Trine/workhorse/brain/brainidx.h); only the include path changed. */
/* Workhorse 6: the brain's index, held in one guest's memory (README.md, slices 1 and 4a).
 *
 * Rows are appended, never moved, until a compaction; a deleted row stays in place with its stamp below zero.
 * A batch of new rows becomes a segment of postings, and every term keeps one range per segment it appears in.
 * Every chunk vector is allocated once at full capacity, because the public API cannot free a guest object:
 * chunks are allocated as they are first needed and reused after a compaction. */
#ifndef BRAINIDX_H
#define BRAINIDX_H

#include "trine.h"
#include <setjmp.h>
#include <stdint.h>

#define PER64 4096u             /* i64 elements per chunk (find.tasm: >> 12) */
#define PER32 8192u             /* u32 elements per chunk (>> 13) */
#define NCH 8191u               /* chunk references per vector: 8191 * 8 bytes is the largest object */
#define KMAX 1000u
#define QMAX 65528u
#define MAX_SEGS 8u             /* compact past this many segments, */
#define DEAD_SHARE 4u           /* or once dead rows exceed live / DEAD_SHARE */

#define LIST_MIN 1u             /* 32 at first; Every word may have a list */
#define LIST_AT 1u              /* a list is made at this use of the term in a process (the first) */
#define WINDOWS_DEFAULT 256L    /* The entries a query's lists hold together to go by windows (swept) */
#define LIST_HEAD 128u          /* A list's best rows kept in order, at most this many */

/* r: (first, count) per segment. lfirst and ln are the term's list in the store (ln 0: none), uses how
 * often a query asked for it alone in a phrase (255: it will have no list). lh entries from lhead
 * are the list's head (its best rows, best first), made when first wanted (lh 0: not yet; HEAD_NONE: the store
 * had no room, it is not asked for again). */
#define HEAD_NONE 0xffffu
#define HEAD_DUE 0xfffeu         /* Asked alone once; its head is made at the next such query */
#define DENSE_NONE 0xffffffffu
#ifndef DENSE_DIV
#define DENSE_DIV 8u            /* (swept) a word holding a 1/DENSE_DIV of the rows may have a dense form */
#endif
typedef struct {
    char *s; uint32_t n, nr, cap; uint64_t *r;
    uint64_t lfirst, lhead; uint32_t ln; uint8_t uses; uint16_t lh;
    uint32_t ldense;            /* 1 + the dense form's first chunk in the store (0: none; DENSE_NONE) */
} Term;

typedef struct {
    TrineVM *vm;
    int64_t sref, S[16];        /* the session object and its words (find.tasm's layout); S[12]: the row marks; */
                                /* S[13]: the store of lists (find.tasm is given it in the query); */
                                /* S[14], S[15]: the window of scores and its place for indices */
    uint64_t lused, lcap;       /* the store's words in use, and its bound (0: no lists) */
    uint64_t lbuilt, luses;     /* lists made; phrases answered from one */
    uint64_t lheads;            /* Queries answered from a head */
    uint64_t lbulk;             /* Queries answered by windows */
    uint64_t lstart;            /* Of them, those whose windows start as a copy of a dense form */
    uint64_t lshort;            /* Heads made from a short list by shead */
    uint64_t ldense, ldwords;   /* Dense forms made, and their words (half the store at most) */
    uint32_t rows, live;        /* rows held (live and dead), and live ones */
    uint64_t T, npost;          /* live tokens; postings held */
    uint32_t segs, dead;
    int64_t *rowid;
    uint32_t *len;
    uint8_t *gone;
    uint32_t caprows;
    Term *term;
    uint32_t nterm;
    /* the pending batch */
    int64_t *xlo, *xhi;
    uint32_t nx, capx;
    int64_t *arow;              /* added rows' rowids */
    uint32_t *acol;             /* 4 token counts per added row */
    uint32_t *atok;             /* each added token: an offset into abuf */
    char *abuf;
    uint32_t na, capa, ntok, captok, nbuf, capbuf;
    uint64_t *byid;             /* idx_mark's lookup: live rows as rowid-sorted (rowid, row) pairs, built once */
    uint32_t nbyid, byid_rows;
    char *tblk, *tblk_end;      /* CuttleSearch: idx_load keeps the terms' text in one block and */
    uint64_t *rblk, *rblk_end;  /* their first ranges in one array; a term that grows or goes leaves them be */
} Index;

/* Load brain.idx (slice 1's format) as one segment. Dies on a malformed file: idxcheck.h's idx_check runs first
 *. idx_validate(0) is a control for the rigs: neither that check nor query.c's. */
void idx_load(Index *ix, TrineVM *vm, const uint8_t *file, size_t len);
void idx_free(Index *ix);       /* what it holds outside its VM; also of an index loaded in part, or never */
/* From idx_soft(&back) to idx_soft(NULL) a fault in this thread jumps back, and idx_why is its reason. */
void idx_soft(jmp_buf *back);
const char *idx_why(void);
void idx_validate(int on);
int idx_validating(void);
void idx_chunkslip(int on);     /* a control for step 4a-4d-4's rig: each chunk of postings starts one late */

/* The pending batch: X and A only record; C applies it whole or refuses it whole. */
void idx_delete(Index *ix, int64_t lo, int64_t hi);
void idx_add(Index *ix, int64_t rowid, const uint32_t ncol[4], char **tokens);
const char *idx_commit(Index *ix);    /* NULL when applied, else why it was refused (the index is unchanged) */
void idx_compact(Index *ix);

/* Resolve tokens into find.tasm's query words. Returns the words used, or 0 when they do not fit. */
/* Row marks (4a-2): the live rows holding these rowids get the mark; how many did. */
long idx_mark_run(Index *ix, const int64_t *rowid, long n, int64_t mark);
void idx_mark_skip(int on);         /* a control: a run's last id is not marked */

size_t idx_query(Index *ix, int64_t *q, char **phr_tok, const long *phr_nt, const int *phr_prefix, long np);

/* Idx_lists: the store's bound in words, set once after idx_load (0: none). idx_list_due: the term a
 * phrase of this one word names, counted as used once more; its number when its list is to be made now, else
 * -1. idx_list_room: the store's first free word with room for `entries` entries after it (its chunks
 * allocated), or -1 when the bound does not allow them. idx_list_set records the list of `rows` at `first`
 * (as `kept` rows: a control gives fewer); idx_list_none marks the term to have no list. idx_query writes a
 * phrase of one listed word as a list unless lists_off is set (the making's own query).
 * idx_list_head: the term's number when tok has a list, else -1; with it the head's first word, its
 * entries (0: not made yet; HEAD_NONE: refused) and the list's rows. idx_head_set records a head of `head`
 * entries at `first` (head 0: refused). */
void idx_lists(Index *ix, uint64_t words);
long idx_list_due(Index *ix, const char *tok);
int idx_list_range(const Index *ix, long term, uint64_t *first, uint64_t *count, uint64_t *fit);
int64_t idx_list_room(Index *ix, long term, uint64_t entries);
void idx_list_set(Index *ix, long term, uint64_t first, uint64_t rows, uint64_t kept);
void idx_list_none(Index *ix, long term);
long idx_list_head(const Index *ix, const char *tok, uint64_t *first, uint32_t *head, uint32_t *rows);
void idx_head_set(Index *ix, long term, uint64_t first, uint64_t head);
void idx_head_due(Index *ix, long term);

/* The query in the form find.tasm's `bulk` reads, when every phrase is one listed word and the lists
 * hold together at least the threshold's entries; 0 when it is not such a query (or has no room). A word the
 * index does not hold is left out. short_by_one is a control: each list ends an entry early.
 * idx_windows sets the threshold (below zero: the default). */
void idx_windows(long entries);

/* Idx_dense_due: the term a phrase of this one word names when it is listed, holds a 1/DENSE_DIV of
 * the rows and has no dense form yet (nor was refused one), else -1; with it its list's first word and the
 * word after its last. idx_dense_room: the first chunk of `*chunks` new chunks of the store for it (the
 * table's rows a window to a chunk), or -1 when the bound does not allow them (dense forms take half the
 * store at most, so that they do not crowd out the lists). idx_dense_set records it
 * (chunk below zero: refused). shift is a control: the form is read one window late. */
long idx_dense_due(const Index *ix, const char *tok, uint64_t *first, uint64_t *end);
int64_t idx_dense_room(Index *ix, uint64_t *chunks);
void idx_dense_set(Index *ix, long term, int64_t chunk);
void idx_dense_shift(int on);
size_t idx_query_bulk(Index *ix, int64_t *q, char **phr_tok, const long *phr_nt, const int *phr_prefix, long np,
                      int short_by_one);
void idx_lists_off(int off);
void idx_phrase_drive(int on);     /* Idx_query may write a phrase from its least frequent token */

#endif
