/* CuttleSearch: answering a query with nothing but Trine. The text is tokenized by a resident
 * tokenizer VM (query/qtok.tasm), which waits paused at its next READ between queries, and ranked by the find VM
 * (query/find.tasm) over the index (brainidx.c). */
#ifndef QUERY_H
#define QUERY_H

#include "index.h"
#include <stddef.h>
#include <stdint.h>

typedef struct Query Query;

typedef struct {
    long rows, matched;         /* hits returned, rows that matched */
    uint64_t steps;             /* the find VM's steps for this query */
    const int64_t *rowid, *score;   /* rows best first; score in Q44, as the brain gives it */
} Hits;

Query *query_open(Prog qtok, Prog find, const Bytes *idx, int jit, char *err, size_t errn);
/* The same, for a program that goes on without this index: what would end the process while the index is loaded (it
 * is damaged, or too large for the VM) gives NULL and the reason. */
Query *query_open_soft(Prog qtok, Prog find, const Bytes *idx, int jit, char *err, size_t errn);

/* mode 'Q': the text's tokens, each a one-token phrase, OR'd (0.9's q). mode 'M': the phrase grammar, an OR of
 * quoted phrases each maybe followed by `*`. Mode 'P' is a control for the rig (H4): the text as ONE phrase.
 * Up to k hits (k <= 1000). Returns 0, or -1 with the reason in err
 * (a malformed match, a query too large). The hits stay valid until the next call. */
int query_run(Query *q, char mode, const char *text, size_t len, long k, Hits *h, char *err, size_t errn);

/* Row marks (4a-2). mode 1: the queries that follow see only these rows; mode 2: all but these; mode 0:
 * every row again. A set lasts until the next call. Returns how many of the rowids are rows of the index. */
long query_mark(Query *q, int mode, const int64_t *rowid, long n);

/* A match's phrases, tokenized as query_run tokenizes them (step 4a-3, for a snippet): *tok the tokens in order,
 * *nt and *pre per phrase. Returns how many phrases, or -1. They stay valid until the next call on q. */
long query_phrases(Query *q, const char *match, size_t len, char ***tok, const long **nt, const int **pre,
                   char *err, size_t errn);

/* Query_lists: the bound of a session's store of lists in megabytes, for the sessions opened after
 * (default 64; 0: no lists, and the VM's memory as before). query_list_control is a control for the rig: 1, a
 * list is recorded one row short; 2, a head is read one entry late; 3, each list ends
 * an entry early in a query answered by windows; 4, a dense form is read one window late.
 * query_list_stats: lists made, the store's words in use, phrases answered from a list, queries answered from
 * a head, queries answered by windows, dense forms made, queries whose windows start from a dense form. */
void query_lists(long megabytes);
void query_windows(long entries);        /* `--windows N`, the window path's threshold */
void query_list_control(int which);
void query_phrase_control(int first);    /* a control: 1 keeps every phrase's first token first */
void query_list_stats(const Query *q, uint64_t *built, uint64_t *words, uint64_t *uses, uint64_t *heads,
                      uint64_t *windows, uint64_t *dense, uint64_t *starts, uint64_t *shorts);

/* The rows the index holds. */
unsigned query_rows(const Query *q);

void query_close(Query *q);

#endif
