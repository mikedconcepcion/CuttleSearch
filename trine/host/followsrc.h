/* What `cuttledb:HOST:PORT/TABLE?...` names, and reading it: the table's rows as the builder wants them. One thread
 * uses a Source at a time; it holds its own connection. */
#ifndef FOLLOWSRC_H
#define FOLLOWSRC_H

#include "wire.h"
#include <stddef.h>
#include <stdint.h>

enum { C_ID, C_TITLE, C_SECTION, C_BODY, C_TAGS, C_ALL };

typedef struct {
    char *text;                         /* the parts below point into it */
    const char *host, *port, *table, *where, *token;
    int db;
    const char *want[C_ALL];            /* the columns asked for by name, or NULL */
    Wire *w;                            /* the reading connection, or NULL */
    char *names;                        /* SHOW TABLES' names at the last mapping */
    int number, idcol;                  /* the table's number, which SUB takes; the id's place in the table */
    char mark[128];                     /* how many rows and the largest id, when it was last looked at */
    long page;                          /* rows asked for at once */
} Source;

/* What came of a step. OFFLINE: no server; MISSING: it has no such database, table or column; FAILED: see the
 * reason. */
enum { F_LIVE, F_OFFLINE, F_MISSING, F_FAILED };

int source_parse(Source *s, const char *path, char *err, size_t errn);      /* 0, or -1 with the reason */
int source_connect(Source *s, char *err, size_t errn);                      /* F_LIVE or F_OFFLINE */

/* Has the table changed in a way nobody told of? *changed 1: its rows are not as many as before, its largest id is
 * another, it is gone or has another number. */
int source_look(Source *s, int *changed, char *err, size_t errn);

/* The table's rows, ids rising: per row an i64 id, then title, section, body and tags as u32 length and bytes. *rows
 * is freed with free(). s->number is the table's number, looked up when it may have changed. */
int source_read(Source *s, uint8_t **rows, size_t *n, char *err, size_t errn);

#endif
