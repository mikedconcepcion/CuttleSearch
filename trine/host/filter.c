/* CuttleSearch: `filter=` on CuttleDB (filter.h). */
#include "filter.h"
#include "cdb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILTER_CAP 767          /* the decoded filter (0.9: char filt[768]) */
#define TERM_CAP   511          /* the query as a scoring atom (0.9: char term[512]) */

static int started, use_jit = 1;

int filter_have(void) { return 1; }
void filter_jit(int on) { use_jit = on; }
void filter_thread_done(void) { cdb_thread_done(); }
void filter_sync(int on) { cdb_snapshot_sync(on); }
void filter_early(void)
{
    cdb_compile_late(1);
    if (!started && !cdb_init_builtin(use_jit)) started = 1;
}
static char reply[1 << 17];     /* a line is at most 64 KB (CuttleDB), and so is a row */

static int line_to(const char *cmd, char *buf, int cap)     /* the reply without its line end; its length */
{
    int r = cdb_exec_line(cmd, buf, cap - 1);
    if (r < 0) r = 0;
    while (r && (buf[r - 1] == '\n' || buf[r - 1] == '\r')) r--;
    buf[r] = 0;
    return r;
}

int filter_line_to(const char *cmd, char *buf, int cap) { return line_to(cmd, buf, cap); }
static int line(const char *cmd) { return line_to(cmd, reply, (int)sizeof reply); }

const char *filter_line(const char *cmd, int *n)
{
    if (!started && cdb_init_builtin(use_jit)) return NULL;
    started = 1;
    *n = line(cmd);
    return reply;
}

static int grow(uint8_t **b, size_t *cap, size_t need)
{
    if (need <= *cap) return 0;
    size_t c = *cap ? *cap : 4096;
    while (c < need) c *= 2;
    uint8_t *nb = realloc(*b, c);
    if (!nb) return -1;
    *b = nb; *cap = c;
    return 0;
}

int filter_load(const char *path, uint8_t **rows, size_t *n, char *err, size_t errn)
{
    char cmd[1200];
    *rows = NULL; *n = 0;
    if (!started && cdb_init_builtin(use_jit)) { snprintf(err, errn, "CuttleDB did not start"); return -1; }
    started = 1;
    if (strlen(path) > 1000 || strpbrk(path, "\r\n")) {
        snprintf(err, errn, "the snapshot's path is too long"); return -1;
    }
    snprintf(cmd, sizeof cmd, "LOAD %s", path);
    line(cmd);
    if (strncmp(reply, "+OK ", 4)) { snprintf(err, errn, "CuttleDB cannot load %s", path); return -1; }
    int hid = atoi(reply + 4);
    snprintf(cmd, sizeof cmd, "COUNT %d 0", hid);
    line(cmd);
    long cnt = strncmp(reply, "+OK ", 4) ? 0 : atol(reply + 4);         /* no table 0: no rows (0.9: empty results) */
    snprintf(cmd, sizeof cmd, "BSEARCH %d 0 1 (0=\"\")", hid);            /* a quoted value needs a STRING column */
    line(cmd);
    int is_str = !strncmp(reply, "+OK", 3);
    uint8_t *b = NULL;
    size_t cap = 0, m = 0;
    for (long r = 0; r < cnt; r++) {
        snprintf(cmd, sizeof cmd, "GET %d 0 %ld", hid, r);
        int len = line(cmd);
        const char *s = reply + 4;
        size_t bl = 0;
        if (is_str && len >= 4 && !strncmp(reply, "+OK ", 4)) {         /* column 0: to the first comma */
            const char *c = memchr(s, ',', (size_t)len - 4);
            bl = c ? (size_t)(c - s) : (size_t)len - 4;
        }
        if (grow(&b, &cap, m + 24 + bl)) { free(b); snprintf(err, errn, "out of memory"); return -1; }
        int64_t id = r;
        uint32_t zero = 0, l32 = (uint32_t)bl;
        memcpy(b + m, &id, 8); m += 8;
        memcpy(b + m, &zero, 4); m += 4;                                /* title */
        memcpy(b + m, &zero, 4); m += 4;                                /* section */
        memcpy(b + m, &l32, 4); m += 4;                                 /* body */
        memcpy(b + m, s, bl); m += bl;
        memcpy(b + m, &zero, 4); m += 4;                                /* tags */
    }
    if (!b && !(b = malloc(1))) { snprintf(err, errn, "out of memory"); return -1; }
    *rows = b; *n = m;
    return hid;
}

static int hexv(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

void filter_run(int hid, long k, const char *q, size_t qn, const char *raw, size_t rawn, int noparen, FilterHits *h)
{
    char filt[FILTER_CAP + 1], term[TERM_CAP + 1], cmd[2200];
    size_t fl = 0, tl = 0;
    h->n = 0;
    /* 0.9: '+' a space, %XX a byte (a '%' without two hex digits stays); then control bytes and '\' are
     * dropped, so the filter cannot end the command line; quotes and operators stay. */
    for (size_t i = 0; i < rawn && fl < FILTER_CAP; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == '+') c = ' ';
        else if (c == '%' && i + 2 < rawn && hexv(raw[i + 1]) >= 0 && hexv(raw[i + 2]) >= 0) {
            c = (unsigned char)(hexv(raw[i + 1]) * 16 + hexv(raw[i + 2]));
            i += 2;
        }
        if (c < 0x20 || c == '\\') continue;
        filt[fl++] = (char)c;
    }
    filt[fl] = 0;
    for (size_t i = 0; i < qn && tl < TERM_CAP; i++) {
        unsigned char c = (unsigned char)q[i];
        if (c < 0x20 || c == '"' || c == '\\') continue;
        term[tl++] = (char)c;
    }
    term[tl] = 0;
    if (!fl && !tl) return;
    const char *open = noparen ? "" : "(", *close = noparen ? "" : ")";
    if (tl && fl) snprintf(cmd, sizeof cmd, "BSEARCH %d 0 %ld 0~\"%s\" AND %s%s%s", hid, k, term, open, filt, close);
    else if (tl) snprintf(cmd, sizeof cmd, "BSEARCH %d 0 %ld 0~\"%s\"", hid, k, term);
    else snprintf(cmd, sizeof cmd, "BSEARCH %d 0 %ld %s%s%s", hid, k, open, filt, close);
    line(cmd);
    /* 0.9's reader of "+OK [id:score;id:score;...]": an error reply has no '[', and gives no hits */
    const char *p = strchr(reply, '[');
    if (!p) return;
    p++;
    while (*p && *p != ']' && h->n < FILTER_MAX) {
        while (*p == ' ') p++;
        long id = 0; int got = 0;
        while (*p >= '0' && *p <= '9') { id = id * 10 + (*p - '0'); p++; got = 1; }
        if (!got) break;
        if (*p == ':') {
            p++;
            size_t sl = 0;
            while (*p && sl < sizeof h->score[0] - 1 &&
                   ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '+' || *p == 'e' || *p == 'E'))
                h->score[h->n][sl++] = *p++;
            if (!sl) h->score[h->n][sl++] = '0';
            h->score[h->n][sl] = 0;
            h->id[h->n++] = id;
        }
        while (*p && *p != ';' && *p != ']') p++;
        if (*p == ';') p++;
    }
}
