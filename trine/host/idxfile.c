/* CuttleSearch: the search index as a file (idxfile.h). */
#include "idxfile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEAD 48
static const uint8_t MAGIC[8] = { 'C', 'S', 'I', 'D', 'X', 0, 0, 2 };

static uint64_t fnv_more(uint64_t h, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

uint64_t fnv64(const uint8_t *p, size_t n) { return fnv_more(1469598103934665603ULL, p, n); }

/* The file's checksum: the index, the bound rows, then the header's other fields (rows, lengths and tag). */
static uint64_t sum_of(const uint8_t *head, const uint8_t *idx, size_t n, const uint8_t *bound, size_t bn)
{
    uint64_t h = fnv_more(fnv64(idx, n), bound, bn);
    return fnv_more(fnv_more(fnv_more(h, head, 24), head + 32, 16), (const uint8_t *)"CSIDX", 5);
}

static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint64_t get64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

int idxfile_write(const char *path, const Bytes *idx, const Bytes *bound, uint64_t rows, uint64_t tag, char *err,
                  size_t errn)
{
    uint8_t head[HEAD];
    size_t bn = bound ? bound->n : 0;
    memcpy(head, MAGIC, 8);
    put64(head + 8, rows); put64(head + 16, idx->n); put64(head + 32, tag); put64(head + 40, bn);
    put64(head + 24, sum_of(head, idx->b, idx->n, bn ? bound->b : NULL, bn));
    FILE *f = fopen(path, "wb");
    int bad = !f || fwrite(head, 1, HEAD, f) != HEAD || fwrite(idx->b, 1, idx->n, f) != idx->n ||
              (bn && fwrite(bound->b, 1, bn, f) != bn);
    if (f && fclose(f)) bad = 1;
    if (bad) snprintf(err, errn, "cannot write the index file %s", path);
    return bad ? -1 : 0;
}

static int read_file(const char *path, Bytes *idx, Bytes *bound, uint64_t *rows, uint64_t *tag, int check,
                     uint8_t *head, char *err, size_t errn)
{
    const char *why = NULL;
    idx->b = NULL; idx->n = 0; bound->b = NULL; bound->n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, errn, "cannot open the index file %s", path); return -1; }
    if (fread(head, 1, HEAD, f) != HEAD) why = "is shorter than its header";
    else if (memcmp(head, MAGIC, 7)) why = "is not an index file";
    else if (head[7] != MAGIC[7]) why = "is of a version this host does not read";
    uint64_t n = why ? 0 : get64(head + 16), bn = why ? 0 : get64(head + 40), size = 0;
    long end = -1;
    if (!why && (fseek(f, 0, SEEK_END) || (end = ftell(f)) < HEAD || fseek(f, HEAD, SEEK_SET)))
        why = "could not be read";
    if (!why) size = (uint64_t)end - HEAD;
    if (!why && (n > size || bn > size || n + bn != size)) why = "is not as long as its header says";
    if (!why && (!(idx->b = malloc((size_t)n + 1)) || !(bound->b = malloc((size_t)bn + 1))))
        why = "does not fit in memory";
    if (!why && (fread(idx->b, 1, (size_t)n, f) != n || fread(bound->b, 1, (size_t)bn, f) != bn))
        why = "could not be read";
    if (!why && check && sum_of(head, idx->b, (size_t)n, bound->b, (size_t)bn) != get64(head + 24))
        why = "is damaged (its checksum does not hold)";
    fclose(f);
    if (why) {
        snprintf(err, errn, "the index file %s %s", path, why);
        free(idx->b); idx->b = NULL; free(bound->b); bound->b = NULL;
        return -1;
    }
    idx->n = (size_t)n; bound->n = (size_t)bn; *rows = get64(head + 8); *tag = get64(head + 32);
    return 0;
}

int idxfile_read(const char *path, Bytes *idx, Bytes *bound, uint64_t *rows, uint64_t *tag, int check, char *err,
                 size_t errn)
{
    uint8_t head[HEAD];
    return read_file(path, idx, bound, rows, tag, check, head, err, errn);
}

int idxfile_read_late(const char *path, Bytes *idx, Bytes *bound, uint64_t *rows, uint64_t *tag, IdxSum *late,
                      char *err, size_t errn)
{
    late->idx = idx; late->bound = bound;
    return read_file(path, idx, bound, rows, tag, 0, late->head, err, errn);
}

int idxfile_sum_ok(const IdxSum *late)
{
    return sum_of(late->head, late->idx->b, late->idx->n, late->bound->b, late->bound->n) == get64(late->head + 24);
}
