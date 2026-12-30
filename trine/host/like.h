/* SQLite's LIKE, and the search of a path for a part (search.c's filter of path parts; like_test.c). */
#ifndef CS_LIKE_H
#define CS_LIKE_H
#include <stdio.h>
#include <string.h>

/* SQLite's LIKE: % any run, _ any one character, ASCII letters without case. */
static int like(const unsigned char *p, const unsigned char *t)
{
    for (; *p; p++, t++) {
        if (*p == '%') {
            while (*p == '%') p++;
            if (!*p) return 1;
            for (; *t; t++) if (like(p, t)) return 1;
            return 0;
        }
        if (!*t) return 0;
        if (*p == '_') { if (*t >= 0xC0) while ((t[1] & 0xC0) == 0x80) t++; continue; }
        unsigned char a = *p, b = *t;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return !*t;
}

/* ASCII letters to lower case, every other byte as it is: what LIKE compares. `to` may be `from`. */
static void fold_ascii(char *to, const char *from)
{
    for (;; to++, from++) {
        char c = *from;
        *to = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
        if (!c) return;
    }
}

/* The pattern for "the path holds this part" (LIKE '%part%'), in pat (1,100 bytes). 1: the part has no wildcard
 * and pat is the part folded, to be searched in the folded path; 0: pat is the LIKE pattern, for the path. */
static int part_pat(char *pat, const char *part)
{
    if (!strpbrk(part, "%_") && strlen(part) < 1000) { fold_ascii(pat, part); return 1; }
    snprintf(pat, 1100, "%%%s%%", part);
    return 0;
}

/* `low` is the path under fold_ascii. */
static int part_in(int plain, const char *pat, const char *path, const char *low)
{
    return plain ? strstr(low, pat) != NULL : like((const unsigned char *)pat, (const unsigned char *)path);
}
#endif
