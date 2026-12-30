#ifndef CS_LINEIN_H
#define CS_LINEIN_H

#include <stddef.h>
#include <stdio.h>

/* One whole line of `in`, however long, without its line ending -> *buf (grown as needed, a NUL after the line),
 * its length at *len: longer than strlen when the line holds NUL bytes. NULL at the end of the input, or when
 * memory ran out (*buf is then NULL). */
char *line_in(FILE *in, char **buf, size_t *cap, size_t *len);

#endif
