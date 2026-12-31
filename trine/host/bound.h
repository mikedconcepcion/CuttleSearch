/* CuttleSearch: the bound rows, kept in the index file behind the index: what is known of
 * each row of a database's table without asking the database (kept.h). They hold for the snapshot they were taken
 * from:
 *   8 bytes  "CSBND" 0 0 2
 *   u8 n, n bytes   the snapshot's stamp (stamp.h: its size and time of change), at most 63 bytes
 *   u64 the rows   i64 the documents, by the reader's own count (or 0)   u32 the kinds   u32 the statuses
 *   each kind's, then each status's name: u8 n, n bytes
 *   u8 the tables, by their numbers rising; each: u8 its number in the snapshot, u8 the cells of
 *     a row, u32 its rows; then row by row, cell by cell: u32 n, n bytes with no 0 among them, a 0 byte
 *   each row, by its id rising: i64 id, i32 line, u32 its place in the table, u8 kind, u8 status
 * The tables are other small ones of the same database, as CuttleDB gave them, for a reader that wants them at once;
 * there may be none. Numbers are little-endian.
 * Nothing here calls the engine. A file may come from elsewhere: bound_read and
 * bound_check refuse what does not hold, and the reader of a row is only called on a part that passed them. */
#ifndef CS_BOUND_H
#define CS_BOUND_H

#include <stddef.h>
#include <stdint.h>

#define BOUND_NAMES 64
#define BOUND_ROW   18
#define BOUND_TABS  8
#define BOUND_CELLS 8

typedef struct { int64_t rowid; int32_t loc; uint32_t dbrow; uint8_t kind, status; } BRow;
typedef struct { uint8_t table, cells; uint32_t rows; const uint8_t *at; } BTab;    /* at: its first row */
typedef struct {
    char stamp[64], kind[BOUND_NAMES][256], status[BOUND_NAMES][256];
    uint64_t nrow; int64_t ndocs; int nkind, nstatus, ntab;
    BTab tab[BOUND_TABS];
    const uint8_t *rows;                /* nrow x BOUND_ROW bytes, inside the bytes read */
} Bound;
typedef struct { uint8_t *b; size_t n, cap; int bad; } BBuf;        /* the tables, being written */

/* The part's header, names and tables, every cell walked. 0, or -1 with the reason: short, long, of another
 * version, a name twice, a table out of order, a cell that runs past the part or is not closed. */
int bound_read(const uint8_t *b, size_t n, Bound *bd, char *err, size_t errn);
/* Its rows: as many as `rows`, ids rising, every place in docs once, each kind and status in its list. 0, or -1. */
int bound_check(const Bound *bd, uint64_t rows, char *err, size_t errn);
void bound_row(const Bound *bd, uint64_t i, BRow *r);
/* Table `table` of a part that bound_read passed, or NULL; and the cells of the row at p into c[], each a string
 * inside the part: -> the row after it. */
const BTab *bound_tab(const Bound *bd, int table);
const uint8_t *bound_cells(const uint8_t *p, int cells, char **c);
/* The tables being written: begin, then each table (numbers rising) and its rows' cells in order. bad is set when
 * memory ran out or a number does not fit; bound_write then refuses. */
void bound_tabs_begin(BBuf *o, int ntab);
void bound_tab_add(BBuf *o, int table, int cells, uint32_t rows);
void bound_cell_add(BBuf *o, const char *s);

/* The part for these rows (sorted by id) and tables, in *out (to free), *n bytes. 0, or -1: out of memory, or a
 * name or the stamp too long, or tables that went bad. */
int bound_write(const char *stamp, const BRow *row, uint64_t nrow, int64_t ndocs, char *const *kind, int nkind,
                char *const *status, int nstatus, const BBuf *tabs, uint8_t **out, size_t *n);

#endif
