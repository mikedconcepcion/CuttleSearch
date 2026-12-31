/* CuttleSearch: rows to brain.idx in memory (index.h). */
#include "index.h"
#include "memhost.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SLICES 64           /* the merge's own limit (trap 9) */
#define TEXT_PER_BUILDER 65536  /* below this much text a builder does not pay (3a addendum) */

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* The end of the row starting at `at`, and its text bytes; 0 if it runs past the buffer. */
static size_t row_end(const uint8_t *rows, size_t n, size_t at, size_t *text)
{
    size_t p = at + 8;
    *text = 0;
    if (p > n) return 0;
    for (int c = 0; c < 4; c++) {
        if (n - p < 4) return 0;
        uint32_t len = rd32(rows + p);
        p += 4;
        if (n - p < len) return 0;
        p += len; *text += len;
    }
    return p;
}

long rows_count(const uint8_t *rows, size_t n)
{
    long c = 0;
    size_t text;
    for (size_t at = 0; at < n; c++) {
        size_t e = row_end(rows, n, at, &text);
        if (!e) return -1;
        at = e;
    }
    return c;
}

int auto_builders(const uint8_t *rows, size_t n)
{
    size_t text = 0, t;
    for (size_t at = 0; at < n; ) { size_t e = row_end(rows, n, at, &t); if (!e) break; text += t; at = e; }
    size_t k = text / TEXT_PER_BUILDER, cores = (size_t)trine_cores();
    if (k > cores) k = cores;
    if (k > MAX_SLICES) k = MAX_SLICES;
    return k < 1 ? 1 : (int)k;
}

typedef struct {
    const uint8_t *in; size_t in_n;     /* this slice's rows */
    Bytes out; int trap; char err[160];
} Slice;

/* What a builder's or the merge's trap means to who started the program, or NULL (the limits: index/build.tasm). */
static const char *why(int trap, int64_t code)
{
    if (trap == TRAP_ALLOC)
        return "too much text for one collection, about 3 million words is the most (README, Limits)";
    if (trap != TRAP_USER) return NULL;
    if (code == 5) return "the rows' numbers must rise from row to row";
    if (code == 6) return "more than 180,000 different words in one collection (README, Limits)";
    if (code == 7) return "a text of more than 16 million words";
    return NULL;
}

/* One program on one slice, in a VM of its own, on an image and JIT already open. */
static void run_one(TrineImage *img, TrineJit *jit, Slice *s)
{
    TrineVM *vm = NULL;
    s->trap = -1;
    if (trine_vm_new(&vm, img, NULL, jit, NULL)) { snprintf(s->err, sizeof s->err, "cannot open a VM"); return; }
    MemIO io = { .in = s->in, .in_n = s->in_n };
    s->trap = mem_run(vm, img, &io, 1);
    if (s->trap != TRAP_NONE) {
        const char *w = why(s->trap, trine_vm_trap_arg(vm));
        snprintf(s->err, sizeof s->err, "%s%strap %s at pc %u", w ? w : "", w ? ": " : "", trine_trap_name(s->trap),
                 trine_vm_pc(vm));
    }
    s->out.b = io.out; s->out.n = io.out_n;
    trine_vm_free(vm);
}

/* The builders as a run-many job (trine_run_many): each worker opens the builder once, then builds slices. */
typedef struct { Prog prog; int jit; Slice *sl; } Builders;
typedef struct { TrineImage *img; TrineJit *jit; int ok; char err[160]; } Builder;

static void *b_open(void *ctx, uint32_t wn)
{
    (void)wn;
    Builders *b = ctx;
    Builder *w = calloc(1, sizeof *w);
    if (w) w->ok = !prog_open(b->prog.b, b->prog.n, b->jit, &w->img, &w->jit, w->err, sizeof w->err);
    return w;
}

static void b_run(void *ctx, void *worker, uint32_t i)
{
    Builders *b = ctx;
    Builder *w = worker;
    if (w && w->ok) run_one(w->img, w->jit, &b->sl[i]);
    else snprintf(b->sl[i].err, sizeof b->sl[i].err, "%s", w ? w->err : "out of host memory");
}

static void b_close(void *ctx, void *worker)
{
    (void)ctx;
    Builder *w = worker;
    if (w && w->ok) { trine_jit_free(w->jit); trine_image_free(w->img); }
    free(w);
}

/* Cut the rows into at most k slices of about equal text, in order; returns how many, with their byte ranges. */
static int cut(const uint8_t *rows, size_t n, int k, size_t *lo, size_t *hi)
{
    size_t total = 0, text;
    for (size_t at = 0; at < n; ) { size_t e = row_end(rows, n, at, &text); total += text + 1; at = e; }
    int s = 0;
    size_t at = 0, sum = 0;
    while (at < n && s < k) {
        lo[s] = at;
        size_t want = total * (size_t)(s + 1) / (size_t)k;
        do { size_t e = row_end(rows, n, at, &text); sum += text + 1; at = e; } while (at < n && (sum < want || s == k - 1));
        hi[s++] = at;
    }
    return s;
}

int build_index(const uint8_t *rows, size_t n, int workers, int slices, Prog builder, Prog merge, int jit,
                int drop_last, Bytes *out, char *err, size_t errn)
{
    out->b = NULL; out->n = 0;
    if (rows_count(rows, n) < 0) { snprintf(err, errn, "the rows are malformed"); return -1; }
    if (slices < 1) slices = 1;
    if (slices > MAX_SLICES) slices = MAX_SLICES;
    size_t lo[MAX_SLICES], hi[MAX_SLICES];
    Slice sl[MAX_SLICES];
    int s = cut(rows, n, slices, lo, hi);
    for (int i = 0; i < s; i++) sl[i] = (Slice){ .in = rows + lo[i], .in_n = hi[i] - lo[i], .trap = -1, .err = "not run" };
    Builders bs = { .prog = builder, .jit = jit, .sl = sl };
    TrineMany job = { .open = b_open, .run = b_run, .close = b_close, .ctx = &bs };
    TrinePool *pool = workers > 1 && s > 1 ? trine_pool_create(workers < s ? workers : s) : NULL;
    trine_run_many(pool, (uint32_t)s, &job);         /* no pool: every slice on this thread, in order */
    trine_pool_destroy(pool);
    int bad = -1;
    for (int i = 0; i < s; i++) if (sl[i].trap != TRAP_NONE && bad < 0) bad = i;
    int rc = -1;
    if (bad >= 0) {
        snprintf(err, errn, "builder of slice %d: %s", bad, sl[bad].err);
    } else {
        size_t fn = 0;
        int fed = drop_last && s > 0 ? s - 1 : s;
        for (int i = 0; i < fed; i++) fn += 8 + sl[i].out.n;
        uint8_t *frame = malloc(fn ? fn : 1);
        size_t p = 0;
        for (int i = 0; frame && i < fed; i++) {
            uint64_t len = sl[i].out.n;
            for (int b = 0; b < 8; b++) frame[p++] = (uint8_t)(len >> (8 * b));
            memcpy(frame + p, sl[i].out.b, sl[i].out.n);
            p += sl[i].out.n;
        }
        Slice m = { .in = frame, .in_n = fn, .trap = -1 };
        TrineImage *img; TrineJit *mj;
        if (!frame) snprintf(err, errn, "out of host memory");
        else if (prog_open(merge.b, merge.n, jit, &img, &mj, m.err, sizeof m.err)) snprintf(err, errn, "merge: %s", m.err);
        else {
            run_one(img, mj, &m);
            trine_jit_free(mj); trine_image_free(img);
            if (m.trap != TRAP_NONE) snprintf(err, errn, "merge: %s", m.err);
            else { *out = m.out; m.out.b = NULL; rc = 0; }
        }
        free(m.out.b);
        free(frame);
    }
    for (int i = 0; i < s; i++) free(sl[i].out.b);
    return rc;
}
