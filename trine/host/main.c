/* cuttlesearch-host: rows in, an index built in this process, queries answered by Trine.
 *
 *   cuttlesearch-host <rows> [--http [ADDR:]PORT [--index NAME=ROWS]... [--allow-origin ORIGIN|any]]
 *                     [--k N | --workers W --slices S] [--nojit] [--dump-index FILE] [--write-index FILE]
 *                     [--db] [--programs DIR] [--prog NAME=FILE] [--control NAME]
 *
 * Workers: by default the physical cores, at most one per 64 KB of text (index.h); they take the slices from a
 * queue. --k N means N workers and N slices. The programs (build, merge, qtok, find and snip .tbin) come from DIR, by
 * default this program's own folder; --prog replaces one.
 *
 * --write-index FILE saves the index built (idxfile.h), and `idx:FILE` in the place of <rows> starts from such a file
 * and builds nothing: `ready <rows> <read ms> <jit|interpreted> 0 0`. A damaged file is refused. --db starts CuttleDB
 * with the program, for lines D that come at once.
 *
 * Wherever rows are named, `snap:FILE` names a CuttleDB snapshot instead: it is loaded into CuttleDB in this process,
 * its table 0's column 0 is the text, and `filter=` works on that index. `cuttledb:HOST:PORT/TABLE` names a table of
 * a running CuttleDB, and the index follows it (follow.h; with --http).
 *
 * --http serves the HTTP API (api.c, net.c; docs/API.md), on 127.0.0.1 unless ADDR is given; the rows are the index
 * `default`, and each --index adds a named one. --allow-origin is the origin whose pages a browser lets read the
 * replies; `any` is every one, and without the option no Access-Control-Allow-Origin is sent.
 *
 * It prints `ready <rows> <build ms> <jit|interpreted> <workers> <slices>`, and with --http then `listening <addr>
 * <port>`. Without --http it answers a request a line on its standard input, which is what the checks use:
 *   Q <k> <text>    the text's words OR'd
 *   M <k> <match>   quoted phrases, `*` prefixes, OR
 *   A + <rowid>...  the matches that follow see only these rows; A - <rowid>...: all but these; A 0: every row;
 *                   A = <rowid>...: as A +, the rows alone in no order with scores of zero
 *   D <line>        a CuttleDB command, run by CuttleDB in this process -> D <its reply>
 *   I               the lists held -> I lists <eight counts>
 *   N, W, G, P, S   the index made again from CuttleDB's rows and saved, rows by number, snippets (keep.h)
 *   -> R <rows> <matched> <steps> <ns> { <rowid> <score Q44> }...   best first
 *   -> E <reason>
 * --control is for the checks only: it plants the named fault, which a check then has to find. */
#include "api.h"
#include "filter.h"
#include "idxfile.h"
#include "index.h"
#include "keep.h"
#include "follow.h"
#include "net.h"
#include "linein.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "snip.h"
#include "brainidx.h"
#include "query.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static uint64_t now_ns(void)
{
    static LARGE_INTEGER f; LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
}
#else
#include <time.h>
static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
#endif

static void die(const char *m) { fprintf(stderr, "cuttlesearch-host: %s\n", m); exit(1); }

static uint8_t *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cuttlesearch-host: cannot open %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) die("cannot read a file");
    fclose(f); *len = (size_t)n;
    return b;
}


#define SLICES_PER_WORKER 1     /* slices a worker takes, by default (3a addendum 2) */

#define NPROG 5
static const char *NAMES[NPROG] = { "build", "merge", "qtok", "find", "snip" };

/* rows -> an index built in this process -> its query VMs. *wk, *sl: the workers and slices used. */
static const char *write_index;         /* --write-index FILE: the index built, framed (idxfile.h) */

/* idx:FILE: an index read from its file, nothing built. check 0 is a control. */
static Bytes file_bound;                /* the file's rows as its database holds them (bound.h) */

static void *sum_thread(void *late) { return idxfile_sum_ok(late) ? late : NULL; }

static Query *open_file(const char *path, const Prog *prog, int jit, int check)
{
    char err[400] = "";
    Bytes idx;
    uint64_t rows, tag;
    IdxSum late;
    pthread_t th;
    int beside = 0;
    if (check ? idxfile_read_late(path, &idx, &file_bound, &rows, &tag, &late, err, sizeof err)
              : idxfile_read(path, &idx, &file_bound, &rows, &tag, 0, err, sizeof err)) die(err);
    if (check) beside = !pthread_create(&th, NULL, sum_thread, &late);  /* the sum beside the load */
    Query *q = query_open(prog[2], prog[3], &idx, jit, err, sizeof err);
    if (check) {                                /* before `ready`, and before anything is answered */
        void *ok = NULL;
        if (beside) pthread_join(th, &ok); else ok = sum_thread(&late);
        if (!ok) {
            snprintf(err, sizeof err, "the index file %s is damaged (its checksum does not hold)", path);
            die(err);
        }
    }
    if (!q) die(err);
    if (check && query_rows(q) != rows) die("the index file's rows are not as many as its header says");
    free(idx.b);
    return q;
}

static Query *open_rows(const uint8_t *rows, size_t rn, int workers, int slices, const Prog *prog, int jit,
                        int drop_last, const char *dump, int *wk, int *sl)
{
    char err[256] = "";
    if (workers <= 0) workers = auto_builders(rows, rn);
    if (slices <= 0) slices = workers * SLICES_PER_WORKER;
    if (slices > 64) slices = 64;
    Bytes idx;
    if (build_index(rows, rn, workers, slices, prog[0], prog[1], jit, drop_last, &idx, err, sizeof err)) die(err);
    Query *q = query_open(prog[2], prog[3], &idx, jit, err, sizeof err);
    if (!q) die(err);
    if (dump) {
        FILE *f = fopen(dump, "wb");
        if (!f || fwrite(idx.b, 1, idx.n, f) != idx.n || fclose(f)) die("cannot write the index");
    }
    if (write_index) {
        char e2[400] = "";
        Bytes bound = { NULL, 0 };
        if (idxfile_write(write_index, &idx, &bound, query_rows(q), fnv64(rows, rn), e2, sizeof e2)) die(e2);
        free(bound.b);
    }
    free(idx.b);
    *wk = workers; *sl = slices;
    return q;
}

#define MAX_NAMED 8
typedef struct { const char *name, *path; uint8_t *rows; size_t rn; Query *q; int hid; Follow *follow; } Named;

/* An index's rows: a rows file, or `snap:FILE`, a CuttleDB snapshot loaded into CuttleDB in this process.
 * *hid is its CuttleDB handle, or -1 for a rows file. */
static uint8_t *source(const char *path, size_t *n, int *hid)
{
    *hid = -1;
    if (strncmp(path, "snap:", 5)) return slurp(path, n);
    uint8_t *rows;
    char err[300];
    *hid = filter_load(path + 5, &rows, n, err, sizeof err);
    if (*hid < 0) die(err);
    return rows;
}

static int good_name(const char *s, size_t n)     /* a collection's name: 1-32 letters or digits, not "default" */
{
    if (!n || n > 32 || (n == 7 && !memcmp(s, "default", 7))) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9'))) return 0;
    return 1;
}

int main(int argc, char **argv)
{
    const char *rows_path = NULL, *dump = NULL, *dir = NULL, *over[NPROG] = { 0 }, *control = "", *http = NULL, *origin = NULL;
    int workers = 0, slices = 0, jit = 1, nnamed = 0;
    Named named[MAX_NAMED];
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--k") && i + 1 < argc) workers = slices = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--workers") && i + 1 < argc) workers = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--slices") && i + 1 < argc) slices = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--nojit")) jit = 0;
        else if (!strcmp(argv[i], "--lists") && i + 1 < argc) query_lists(atol(argv[++i]));
        else if (!strcmp(argv[i], "--windows") && i + 1 < argc) query_windows(atol(argv[++i]));
        else if (!strcmp(argv[i], "--dump-index") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--write-index") && i + 1 < argc) write_index = argv[++i];
        else if (!strcmp(argv[i], "--db")) filter_early();      /* the lines D come at once */
        else if (!strcmp(argv[i], "--programs") && i + 1 < argc) dir = argv[++i];
        else if (!strcmp(argv[i], "--control") && i + 1 < argc) control = argv[++i];
        else if (!strcmp(argv[i], "--http") && i + 1 < argc) http = argv[++i];
        else if (!strcmp(argv[i], "--allow-origin") && i + 1 < argc) origin = argv[++i];
        else if (!strcmp(argv[i], "--index") && i + 1 < argc) {
            char *eq = strchr(argv[++i], '=');
            if (!eq || nnamed == MAX_NAMED || !good_name(argv[i], (size_t)(eq - argv[i]))) die("--index NAME=ROWS: NAME 1-32 letters or digits, not default; at most 8");
            *eq = 0;
            for (int j = 0; j < nnamed; j++) if (!strcmp(named[j].name, argv[i])) die("--index: a name twice");
            named[nnamed].name = argv[i]; named[nnamed++].path = eq + 1;
        }
        else if (!strcmp(argv[i], "--prog") && i + 1 < argc) {
            char *eq = strchr(argv[++i], '=');
            int w = -1;
            for (int p = 0; eq && p < NPROG; p++) if ((size_t)(eq - argv[i]) == strlen(NAMES[p]) && !strncmp(argv[i], NAMES[p], strlen(NAMES[p]))) w = p;
            if (w < 0) die("--prog NAME=FILE, NAME one of build, merge, qtok, find, snip");
            over[w] = eq + 1;
        } else if (argv[i][0] != '-' && !rows_path) rows_path = argv[i];
        else die("usage: cuttlesearch-host <rows> [--k N] [--nojit] [--dump-index FILE] [--programs DIR] [--prog NAME=FILE]");
    }
    if (!rows_path) die("usage: cuttlesearch-host <rows> [options]");
    if (nnamed && !http) die("--index needs --http");
    char addr[64] = "127.0.0.1";
    long port = -1;
    if (http) {
        const char *colon = strrchr(http, ':'), *ps = colon ? colon + 1 : http;
        char *e;
        if (colon && (size_t)(colon - http) < sizeof addr) snprintf(addr, sizeof addr, "%.*s", (int)(colon - http), http);
        else if (colon) die("--http: the address is too long");
        port = strtol(ps, &e, 10);
        if (e == ps || *e || port < 0 || port > 65535) die("--http [ADDR:]PORT, PORT 0-65535");
    }
    char base[1024] = ".";
    if (dir) snprintf(base, sizeof base, "%s", dir);
    else {
        const char *s = strrchr(argv[0], '/'), *b = strrchr(argv[0], '\\');
        if (b > s) s = b;
        if (s) snprintf(base, sizeof base, "%.*s", (int)(s - argv[0]), argv[0]);
    }
    Prog prog[NPROG];
    for (int p = 0; p < NPROG; p++) {
        char path[1200];
        if (over[p]) snprintf(path, sizeof path, "%s", over[p]); else snprintf(path, sizeof path, "%s/%s.tbin", base, NAMES[p]);
        prog[p].b = slurp(path, &prog[p].n);
    }
    size_t rn = 0;
    int hid = -1, from_file = !strncmp(rows_path, "idx:", 4);
    int live = follow_is(rows_path);
    uint8_t *rows = from_file || live ? NULL : source(rows_path, &rn, &hid);
    if (live && (!http || dump)) die("cuttledb:HOST:PORT/TABLE is for --http");

    char err[400] = "";
    uint64_t t0 = now_ns();
    int wk = 0, sl = 0, w2, s2;
    if (from_file && (http || dump || write_index)) die("idx:FILE is for the line protocol, and nothing is built from it");
    if (!strcmp(control, "noidxvalid")) idx_validate(0);        /* a control: the index's numbers are trusted */
    if (!strcmp(control, "chunkslip")) idx_chunkslip(1);        /* a control: a planted fault */
    if (!strcmp(control, "phrase-first")) query_phrase_control(1); /* a control */
    if (!strcmp(control, "markskip")) idx_mark_skip(1);           /* a control */
    if (!strcmp(control, "nosentinel")) snip_no_zero(1);          /* a control */
    if (!strcmp(control, "notri")) snip_tri_control(1);           /* controls */
    if (!strcmp(control, "tri3")) snip_tri_control(2);
    if (!strcmp(control, "list-short")) query_list_control(1); /* a control: a list one row short */
    if (!strcmp(control, "head-skip")) query_list_control(2);  /* a control: a head read one entry late */
    if (!strcmp(control, "bulk-short")) query_list_control(3); /* a control: lists an entry short */
    if (!strcmp(control, "shead-off")) query_list_control(5);   /* a control: no head from a short list */
    if (!strcmp(control, "dense-shift")) query_list_control(4); /* a control: a dense form a window late */
    Follow *follow = live ? follow_start("default", rows_path, prog, jit, workers, slices, control, err, sizeof err)
                          : NULL;
    if (live && !follow) die(err);
    Query *q = live ? NULL
             : from_file ? open_file(rows_path + 4, prog, jit, strcmp(control, "noidxcheck") && idx_validating())
                         : open_rows(rows, rn, workers, slices, prog, jit, !strcmp(control, "drop-last"), dump, &wk, &sl);
    for (int j = 0; j < nnamed; j++) {
        named[j].follow = NULL;
        if (follow_is(named[j].path)) {
            if (!(named[j].follow = follow_start(named[j].name, named[j].path, prog, jit, workers, slices, control, err,
                                                 sizeof err))) die(err);
            continue;
        }
        named[j].rows = source(named[j].path, &named[j].rn, &named[j].hid);
        named[j].q = open_rows(named[j].rows, named[j].rn, workers, slices, prog, jit, 0, NULL, &w2, &s2);
    }
    Collection first = { 0 };
    if (follow) { follow_take(follow, &first); q = first.q; }
    uint64_t t1 = now_ns();
    printf("ready %u %.3f %s %d %d\n", query_rows(q), (double)(t1 - t0) / 1e6, jit ? "jit" : "interpreted", wk, sl);
    fflush(stdout);
    if (http) {
        Collection col[1 + MAX_NAMED];
        Api api = { .col = col, .ncol = 1 + nnamed, .nodecode = !strcmp(control, "http-nodecode"),
                    .reverse = !strcmp(control, "http-reverse"), .noparen = !strcmp(control, "filter-noparen"),
                    .score4 = !strcmp(control, "filter-score4"), .stoplong = !strcmp(control, "http-stoplong"),
                    .one = !strcmp(control, "http-one"), .nodeadline = !strcmp(control, "http-nodeadline"),
                    .origin = !origin ? NULL : !strcmp(origin, "any") ? "*" : origin };
        size_t on = origin ? strlen(origin) : 1;                /* It becomes a header's value */
        for (size_t j = 0; origin && j < on; j++) if (origin[j] <= ' ' || origin[j] > '~') on = 0;
        if (!on || on > 200) die("--allow-origin ORIGIN|any: an origin of 1 to 200 printable characters");
        if (follow) col[0] = first;
        else {
            if (api_collection(&col[0], "default", q, rows, rn)) die("the rows are malformed");
            col[0].hid = hid;
        }
        for (int j = 0; j < nnamed; j++) {
            if (named[j].follow) { follow_take(named[j].follow, &col[1 + j]); continue; }
            if (api_collection(&col[1 + j], named[j].name, named[j].q, named[j].rows, named[j].rn)) die("the rows of an --index are malformed");
            col[1 + j].hid = named[j].hid;
        }
        net_serve(&api, addr, (int)port);
        die("cannot listen there (in use, or a bad address?)");
    }

#ifdef _WIN32                           /* a text-mode input ends at a Ctrl-Z byte, and a line may hold one */
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    char *line = NULL; size_t cap = 0, n;
    Keep keep = { .prog = prog, .jit = jit, .workers = workers, .slices = slices, .made = { .hid = -1 },
                  .part = &file_bound };
    while (line_in(stdin, &line, &cap, &n)) {
        if (!n) continue;
        if (strlen(line) != n) {                                /* a text protocol: no line holds a NUL byte */
            printf("E a line with a NUL byte is not read\n");
            fflush(stdout);
            continue;
        }
        if (line[0] == 'D' && line[1] == ' ') {                 /* a CuttleDB command, answered in this process */
            int dn = 0;
            const char *d = filter_line(line + 2, &dn);
            if (!d) printf(filter_have() ? "E CuttleDB did not start\n" : "E this build has no database\n");
            else if (memchr(d, '\n', (size_t)dn)) printf("E the reply has more than one line\n");
            else printf("D %s\n", d);
            fflush(stdout);
            continue;
        }
        if (keep_line(&keep, line, n, &q, stdout)) continue;
        if (line[0] == 'I' && n == 1) {                         /* The lists held */
            uint64_t lb = 0, lw = 0, lu = 0, lh = 0, lk = 0, ld = 0, ls = 0, lo = 0;
            query_list_stats(q, &lb, &lw, &lu, &lh, &lk, &ld, &ls, &lo);
            printf("I lists %llu %llu %llu %llu %llu %llu %llu %llu\n", (unsigned long long)lb, (unsigned long long)lw,
                   (unsigned long long)lu, (unsigned long long)lh, (unsigned long long)lk, (unsigned long long)ld,
                   (unsigned long long)ls, (unsigned long long)lo);
            fflush(stdout);
            continue;
        }
        if (line[0] == 'A' && line[1] == ' ') {                 /* row marks for the matches that follow */
            static int64_t *ids; static size_t capids;
            int am = line[2] == '+' ? 1 : line[2] == '-' ? 2 : line[2] == '=' ? 3 : line[2] == '0' ? 0 : -1;
            size_t ni = 0;
            char *p = line + 3, *q2;
            for (; am > 0; p = q2) {
                long long v = strtoll(p, &q2, 10);
                if (q2 == p) break;
                if (ni == capids) { capids = capids ? capids * 2 : 1024; ids = realloc(ids, capids * 8); if (!ids) die("out of host memory"); }
                ids[ni++] = v;
            }
            while (*p == ' ') p++;
            if (am < 0 || *p) { printf("E bad request\n"); fflush(stdout); continue; }
            long marked = query_mark(q, strcmp(control, "nomark") ? am : 0, ids, (long)ni);
            printf("A %ld\n", marked);
            fflush(stdout);
            continue;
        }
        char mode = line[0], *e;
        long kk = n > 2 ? strtol(line + 2, &e, 10) : -1;
        if ((mode != 'Q' && mode != 'M') || n < 3 || line[1] != ' ' || e == line + 2) { printf("E bad request\n"); fflush(stdout); continue; }
        if (*e == ' ') e++;
        if (mode == 'Q' && !strcmp(control, "phrase")) mode = 'P';
        Hits h;
        uint64_t a = now_ns();
        int rc = query_run(q, mode, e, n - (size_t)(e - line), kk, &h, err, sizeof err);
        uint64_t ns = now_ns() - a;
        if (rc) { printf("E %s\n", err); fflush(stdout); continue; }
        printf("R %ld %ld %llu %llu", h.rows, h.matched, (unsigned long long)h.steps, (unsigned long long)ns);
        for (long r = 0; r < h.rows; r++) printf(" %lld %lld", (long long)h.rowid[r], (long long)h.score[r]);
        printf("\n");
        fflush(stdout);
    }
    query_close(q);
    if (!line && cap) die("out of host memory");
    free(line); free(rows);
    for (int p = 0; p < 4; p++) free((void *)prog[p].b);
    return 0;
}
