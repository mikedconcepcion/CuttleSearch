/* CuttleSearch: the host's line reader (main.c), in a file of its own since step 4a-4h so that it can be run
 * under the sanitizers (host/fuzz.c). */
#include "linein.h"
#include <stdlib.h>
#include <string.h>

/* one whole line, however long, without its line ending; *len counts the NUL bytes it may hold */
char *line_in(FILE *in, char **buf, size_t *cap, size_t *len)
{
    size_t n = 0;
    for (;;) {
        if (n + 2 >= *cap) { *cap = *cap ? *cap * 2 : 1 << 16; *buf = realloc(*buf, *cap); if (!*buf) return NULL; }
        size_t room = *cap - n > 4096 ? 4096 : *cap - n;      /* a piece at a time: the fill below is small */
        memset(*buf + n, '\n', room);                       /* so the end is found though the line holds NULs */
        if (!fgets(*buf + n, (int)room, in)) { if (!n) return NULL; break; }
        size_t got = room;                                  /* fgets wrote a NUL after what it read */
        while (got && (*buf)[n + got - 1] == '\n') got--;
        if (got && (*buf)[n + got - 1] == 0) got--;
        n += got;
        if (n && (*buf)[n - 1] == '\n') break;
        if (got + 1 < room) break;                          /* a short read without a line end: the input ended */
    }
    (*buf)[n] = 0;                                          /* the input may end where a piece ended */
    while (n && ((*buf)[n - 1] == '\n' || (*buf)[n - 1] == '\r')) (*buf)[--n] = 0;
    *len = n;
    return *buf;
}
