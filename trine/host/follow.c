/* An index that follows a table of a running CuttleDB (follow.h). */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L         /* clock_gettime, nanosleep and the clock of a condition */
#endif
#include "follow.h"
#include "followsrc.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LOOK_MS   1000                  /* a look at the table when nothing is told */
#define SLICE_MS  200                   /* a listener that hears nothing looks up: has the table's number changed? */
#define AGAIN_MS  10000                 /* a table that could not be indexed is tried again */
#define START_MS  10000                 /* trying to connect at the start */
#define PING_MS   15000                 /* a listener that hears nothing says so, or the server closes it */
#define REST_MAX  10000

typedef struct Set { struct Set *next; Collection col; uint8_t *rows; size_t n; Query *q; } Set;

struct Follow {
    const char *name;
    Source s;                           /* the builder's */
    Source ear;                         /* the listener's: the same words, a connection of its own */
    const Prog *prog;
    int jit, workers, slices, deaf, nolook, keep, leak, torn;
    Set *last;                          /* the newest one built: the builder's */
    pthread_mutex_t m;                  /* over what follows */
    pthread_cond_t c;
    clockid_t clock;
    unsigned long long heard;
    int number;                         /* the table's number, or -1: what the listener asks for */
    int state;
    Set *ready, *serving, *old;
};

int follow_is(const char *path) { return !strncmp(path, "cuttledb:", 9); }

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static void rest(uint64_t ms)
{
    struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 };
    nanosleep(&t, NULL);
}

static void set_free(Set *s)
{
    if (!s) return;
    if (s->q) query_close(s->q);
    api_collection_free(&s->col);
    free(s->rows); free(s);
}

/* ---- the builder --------------------------------------------------------------------------------------------- */

static Set *build(Follow *f, uint8_t *rows, size_t n, int first, char *err, size_t errn)
{
    Bytes idx;
    Set *s = calloc(1, sizeof *s);
    if (!s) { free(rows); snprintf(err, errn, "out of host memory"); return NULL; }
    s->rows = rows; s->n = n;
    int w = f->workers > 0 ? f->workers : auto_builders(rows, n);
    int sl = f->slices > 0 ? f->slices : w;                         /* as at the start: a slice has its limits */
    if (!first && f->workers <= 0 && w > 1) w /= 2;                 /* searches are answered beside it */
    if (!build_index(rows, n, w, sl > 64 ? 64 : sl, f->prog[0], f->prog[1], f->jit, 0, &idx, err, errn)) {
        if (f->torn && !first) idx.b[idx.n / 2] ^= 0x55;            /* a planted fault: an index that is damaged */
        s->q = query_open_soft(f->prog[2], f->prog[3], &idx, f->jit, err, errn);
        free(idx.b);
        if (s->q && !api_collection(&s->col, f->name, s->q, rows, n)) return s;
        if (s->q) snprintf(err, errn, "the rows are malformed");
    }
    set_free(s);
    return NULL;
}

/* One round: the table read, and an index of it laid ready unless its rows are the last ones. *built: there was
 * work. */
static int one_round(Follow *f, int *built, char *err, size_t errn)
{
    uint8_t *rows = NULL;
    size_t n = 0;
    int r = source_connect(&f->s, err, errn);
    if (!r && (r = source_read(&f->s, &rows, &n, err, errn)) == F_OFFLINE)      /* closed for being idle, perhaps */
        if (!(r = source_connect(&f->s, err, errn))) r = source_read(&f->s, &rows, &n, err, errn);
    *built = 0;
    if (r == F_MISSING) { n = 0; if (!(rows = malloc(1))) r = F_FAILED; }       /* nothing is there: nothing is found */
    if (r != F_LIVE && r != F_MISSING) return r;
    if (f->last && f->last->n == n && !memcmp(f->last->rows, rows, n)) { free(rows); return r; }
    char why[300];
    *built = 1;
    Set *s = build(f, rows, n, !f->last, why, sizeof why), *skipped;
    if (!s) { snprintf(err, errn, "%s", why); return F_FAILED; }
    pthread_mutex_lock(&f->m);
    skipped = f->ready;                                             /* laid ready and never taken */
    f->ready = s;
    pthread_mutex_unlock(&f->m);
    f->last = s;
    set_free(skipped);
    return r;
}

static void free_old(Follow *f)
{
    pthread_mutex_lock(&f->m);
    Set *o = f->old;
    if (!f->leak) f->old = NULL;
    pthread_mutex_unlock(&f->m);
    while (o && !f->leak) { Set *next = o->next; set_free(o); o = next; }
}

static void tell(Follow *f, int state, const char *why)         /* the state, and a line when it is a new one */
{
    pthread_mutex_lock(&f->m);
    int was = f->state;
    f->state = state;
    f->number = f->s.number;
    pthread_mutex_unlock(&f->m);
    if (was == state) return;
    if (state == F_LIVE) fprintf(stderr, "cuttlesearch-host: index %s: following again\n", f->name);
    else fprintf(stderr, "cuttlesearch-host: index %s: %s (%s)\n", f->name, why,
                 state == F_MISSING ? "nothing is found until it is there" : "the last index answers until then");
    fflush(stderr);
}

/* Until something is heard, or ms have passed. 1: heard. */
static int wait_heard(Follow *f, unsigned long long seen, uint64_t ms)
{
    struct timespec t;
    clock_gettime(f->clock, &t);
    t.tv_sec += (time_t)(ms / 1000); t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&f->m);
    int e = 0;
    while (f->heard == seen && !e) e = pthread_cond_timedwait(&f->c, &f->m, &t);
    int heard = f->heard != seen;
    pthread_mutex_unlock(&f->m);
    return heard;
}

static void *builder(void *arg)
{
    Follow *f = arg;
    unsigned long long seen = 0;
    int state = F_LIVE, go = 0;
    uint64_t tried = now_ms();
    char err[400];
    for (;;) {
        if (!go) go = wait_heard(f, seen, state == F_OFFLINE ? LOOK_MS / 2 : LOOK_MS);
        free_old(f);
        if (!go && state == F_OFFLINE) go = 1;
        if (!go && state == F_FAILED && now_ms() - tried >= AGAIN_MS) go = 1;
        if (!go && !f->nolook) {
            int r = source_connect(&f->s, err, sizeof err);
            if (!r) r = source_look(&f->s, &go, err, sizeof err);
            if (r) go = 1;                                          /* the round finds out what it is */
        }
        if (!go) continue;
        pthread_mutex_lock(&f->m);
        seen = f->heard;                                            /* what is told from here on is another round's */
        pthread_mutex_unlock(&f->m);
        uint64_t t0 = now_ms();
        int built = 0;
        *err = 0;
        state = one_round(f, &built, err, sizeof err);
        tell(f, state, err);
        tried = now_ms();
        go = 0;
        if (built) rest(tried - t0 > REST_MAX ? REST_MAX : tried - t0);
    }
    return NULL;
}

/* ---- the listener -------------------------------------------------------------------------------------------- */

static int heard(Follow *f, int number)         /* something may have changed; -1: the table has another number now */
{
    pthread_mutex_lock(&f->m);
    if (!f->deaf) f->heard++;
    int same = f->number == number;
    pthread_cond_signal(&f->c);
    pthread_mutex_unlock(&f->m);
    return same ? 0 : -1;
}

static void listen_to(Follow *f, int number)    /* until the connection is gone or the table's number is another */
{
    char line[64], *a, err[300];
    if (source_connect(&f->ear, err, sizeof err)) return;
    snprintf(line, sizeof line, "SUB %d %d", f->ear.db, number);
    if (wire_ask(f->ear.w, line, &a) < 3 || memcmp(a, "+OK", 3)) return;
    if (heard(f, number)) return;                                   /* what happened before the SUB was not told */
    for (int quiet = 0; ; ) {
        long n = wire_line(f->ear.w, &a, SLICE_MS);
        if (n == WIRE_NONE) {
            quiet += SLICE_MS;
            if (quiet == PING_MS && wire_send(f->ear.w, "PING")) return;
            if (quiet > 2 * PING_MS) return;                        /* not even that is answered */
            pthread_mutex_lock(&f->m);
            int moved = f->number != number;
            pthread_mutex_unlock(&f->m);
            if (moved) return;
            continue;
        }
        quiet = 0;
        int told = 0;
        for (; n >= 0; n = wire_line(f->ear.w, &a, 0)) told |= n > 4 && !memcmp(a, ">EVT", 4);
        if (n == WIRE_GONE) told = 1;                               /* the builder finds out why */
        if (told && heard(f, number)) return;
        if (n == WIRE_GONE) return;
    }
}

static void *listener(void *arg)
{
    Follow *f = arg;
    for (;;) {
        pthread_mutex_lock(&f->m);
        int number = f->number;
        pthread_mutex_unlock(&f->m);
        if (number >= 0) listen_to(f, number);
        wire_close(f->ear.w);
        f->ear.w = NULL;
        rest(200);
    }
    return NULL;
}

/* ---- the start, and the side that answers searches ----------------------------------------------------------- */

static int thread(void *(*run)(void *), Follow *f)
{
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, (size_t)8 << 20);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    int r = pthread_create(&t, &a, run, f);
    pthread_attr_destroy(&a);
    return r;
}

Follow *follow_start(const char *name, const char *path, const Prog *prog, int jit, int workers, int slices,
                     const char *control, char *err, size_t errn)
{
    Follow *f = calloc(1, sizeof *f);
    if (!f) { snprintf(err, errn, "out of host memory"); return NULL; }
    if (source_parse(&f->s, path, err, errn) || source_parse(&f->ear, path, err, errn)) return NULL;
    f->name = name; f->prog = prog; f->jit = jit; f->workers = workers; f->slices = slices;
    f->deaf = !strcmp(control, "follow-deaf"); f->nolook = !strcmp(control, "follow-nopoll");
    f->keep = !strcmp(control, "follow-keep"); f->leak = !strcmp(control, "follow-leak");
    f->torn = !strcmp(control, "follow-torn");
    if (!strcmp(control, "follow-comma")) wire_comma = 1;
    f->number = -1;
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    f->clock = CLOCK_REALTIME;
#ifndef __APPLE__
    if (!pthread_condattr_setclock(&ca, CLOCK_MONOTONIC)) f->clock = CLOCK_MONOTONIC;
#endif
    pthread_mutex_init(&f->m, NULL);
    pthread_cond_init(&f->c, &ca);
    uint64_t t0 = now_ms();
    int built, r;
    while ((r = one_round(f, &built, err, errn)) == F_OFFLINE && now_ms() - t0 < START_MS) rest(200);
    if (r) return NULL;                                             /* at the start it must work */
    f->number = f->s.number;
    if (thread(builder, f) || thread(listener, f)) { snprintf(err, errn, "cannot start a thread"); return NULL; }
    return f;
}

void follow_take(Follow *f, Collection *c)
{
    pthread_mutex_lock(&f->m);
    Set *s = f->ready;
    if (s && !(f->keep && f->serving)) {
        if (f->serving) { f->serving->next = f->old; f->old = f->serving; }
        f->serving = s; f->ready = NULL;
        *c = s->col;
        c->follow = f;
    }
    pthread_mutex_unlock(&f->m);
}

const char *follow_state(Follow *f)
{
    static const char *const S[] = { "live", "offline", "missing", "failed" };
    pthread_mutex_lock(&f->m);
    int s = f->state;
    pthread_mutex_unlock(&f->m);
    return S[s];
}
