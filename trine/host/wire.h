/* A connection to a running CuttleDB: a line, its answer, and the cells of an SQL answer. Plain TCP, no TLS. */
#ifndef WIRE_H
#define WIRE_H

#include <stddef.h>

typedef struct Wire Wire;

/* Connects within 3 s and gives the password, when there is one. NULL with the reason in err. */
Wire *wire_open(const char *host, const char *port, const char *token, char *err, size_t errn);
void wire_close(Wire *w);

int wire_send(Wire *w, const char *line);               /* a line, its end added; -1: the connection is gone */

/* The next line, without its end, waited for at most ms: its length, WIRE_NONE when none came, or WIRE_GONE. The
 * bytes are the connection's own, may be changed in place, and last until the next call. */
#define WIRE_NONE (-1)
#define WIRE_GONE (-2)
long wire_line(Wire *w, char **line, int ms);

long wire_ask(Wire *w, const char *line, char **answer);    /* a line and its answer; WIRE_GONE after 30 s without */

/* The cells of `[name:type,...;value,...;...]`, one after the other, unescaped in place. */
typedef struct { char *p, *end; } Cells;
typedef struct { char *s; size_t n; int null; } Cell;
/* The mark after the cell: ',' (more in the row), ';' (the row's last), ']' (the answer's last); 'E': the server broke
 * the answer off there; 0: the answer is not whole. */
int cell_next(Cells *c, Cell *out);

extern int wire_comma;          /* a control: an escaped comma ends a cell */

#endif
