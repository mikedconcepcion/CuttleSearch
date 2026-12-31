/* CuttleSearch: 0.9's HTTP API as rules (api.h). Each rule cites where it comes from: API.md, or the
 * shipped 0.9 server where API.md is silent. */
#include "api.h"
#include "filter.h"
#include "follow.h"
#include "trine.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_CAP  8192          /* a longer request line: 413 (API.md) */
#define VALUE_CAP 1024          /* q, match, filter: 0.9's cap; its scan takes one byte more, so 1,025 are served */
#define INDEX_CAP 32            /* index (0.9) */
#define MODE_CAP  16            /* mode (0.9) */
#define TEXT_CAP  280           /* a hit's text, in bytes of the body (API.md) */

/* ---- output ------------------------------------------------------------ */
void buf_add(Buf *b, const void *p, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 1024;
        while (c < b->n + n + 1) c *= 2;
        char *nb = realloc(b->b, c);
        if (!nb) return;                    /* out of memory: the reply is cut short, and the connection closes */
        b->b = nb; b->cap = c;
    }
    memcpy(b->b + b->n, p, n);
    b->n += n;
    b->b[b->n] = 0;
}
void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
static void buf_fmt(Buf *b, const char *fmt, ...)
{
    char t[128];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (n > 0) buf_add(b, t, (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}
static void line_out(Buf *b, const char *s) { buf_str(b, s); buf_add(b, "\r\n", 2); }

/* The length of the valid UTF-8 character at s (n bytes left), or 0. */
static size_t utf8_len(const uint8_t *s, size_t n)
{
    uint8_t c = s[0], lo = 0x80, hi = 0xBF;
    size_t len;
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) len = 2;
    else if (c >= 0xE0 && c <= 0xEF) { len = 3; if (c == 0xE0) lo = 0xA0; if (c == 0xED) hi = 0x9F; }
    else if (c >= 0xF0 && c <= 0xF4) { len = 4; if (c == 0xF0) lo = 0x90; if (c == 0xF4) hi = 0x8F; }
    else return 0;
    if (n < len || s[1] < lo || s[1] > hi) return 0;
    for (size_t k = 2; k < len; k++) if (s[k] < 0x80 || s[k] > 0xBF) return 0;
    return len;
}

/* s as the inside of a JSON string: at most `cap` bytes of s, cut between characters; a byte that does not begin a
 * valid UTF-8 character becomes U+FFFD (3b). */
static void json_text(Buf *b, const uint8_t *s, size_t n, size_t cap)
{
    for (size_t i = 0; i < n; ) {
        size_t len = utf8_len(s + i, n - i);
        if (i + (len ? len : 1) > cap) break;
        if (!len) { buf_add(b, "\xEF\xBF\xBD", 3); i++; continue; }
        uint8_t c = s[i];
        if (c == '"') buf_add(b, "\\\"", 2);
        else if (c == '\\') buf_add(b, "\\\\", 2);
        else if (c == '\n') buf_add(b, "\\n", 2);
        else if (c == '\r') buf_add(b, "\\r", 2);
        else if (c == '\t') buf_add(b, "\\t", 2);
        else if (c < 0x20) buf_fmt(b, "\\u%04x", c);
        else buf_add(b, s + i, len);
        i += len;
    }
}

/* ---- the collections --------------------------------------------------- */
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

int api_collection(Collection *c, const char *name, Query *q, const uint8_t *rows, size_t n)
{
    memset(c, 0, sizeof *c);
    c->name = name; c->q = q; c->hid = -1;
    long cnt = rows_count(rows, n);
    if (cnt < 0) return -1;
    size_t m = cnt ? (size_t)cnt : 1;
    c->id = malloc(m * sizeof *c->id); c->body = malloc(m * sizeof *c->body); c->blen = malloc(m * sizeof *c->blen);
    if (!c->id || !c->body || !c->blen) { api_collection_free(c); return -1; }
    size_t p = 0;
    for (long r = 0; r < cnt; r++) {
        memcpy(&c->id[r], rows + p, 8);
        p += 8;
        for (int f = 0; f < 4; f++) {           /* title, section, body, tags: the text is the body */
            uint32_t len = rd32(rows + p);
            p += 4;
            if (f == 2) { c->body[r] = rows + p; c->blen[r] = len; }
            p += len;
        }
    }
    c->nrows = cnt;
    return 0;
}

void api_collection_free(Collection *c) { free(c->id); free(c->body); free(c->blen); c->id = NULL; c->body = NULL; c->blen = NULL; }

static long row_of(const Collection *c, int64_t id)    /* rowids ascending: a binary search; -1 if absent */
{
    long lo = 0, hi = c->nrows - 1;
    while (lo <= hi) {
        long mid = lo + (hi - lo) / 2;
        if (c->id[mid] == id) return mid;
        if (c->id[mid] < id) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* ---- replies, header for header as 0.9 wrote them ----------------------- */
#define SERVER "Server: CuttleSearch/" CS_VERSION

/* The origin a browser's page may read the replies from: the operator's --allow-origin (`*` for
 * `any`, which is what 0.9 always sent), or none. Set by api_reply for the reply it writes. */
static const char *ORIGIN;

static void origin_out(Buf *o)
{
    if (!ORIGIN) return;
    buf_str(o, "Access-Control-Allow-Origin: "); line_out(o, ORIGIN);
}

static int ok_head(Buf *o, const char *ctype, const char *cache)
{
    line_out(o, "HTTP/1.1 200 OK"); line_out(o, ctype); origin_out(o);
    line_out(o, SERVER); line_out(o, "X-Content-Type-Options: nosniff"); line_out(o, cache);
    line_out(o, "Connection: close"); line_out(o, "");
    return 200;
}

static int error(Buf *o, int status, const char *code, const char *msg, int server)
{
    static const struct { int s; const char *line; } ST[] = {
        { 400, "HTTP/1.1 400 Bad Request" }, { 404, "HTTP/1.1 404 Not Found" }, { 405, "HTTP/1.1 405 Method Not Allowed" },
        { 413, "HTTP/1.1 413 Payload Too Large" }, { 501, "HTTP/1.1 501 Not Implemented" } };
    for (size_t i = 0; i < sizeof ST / sizeof *ST; i++) if (ST[i].s == status) line_out(o, ST[i].line);
    line_out(o, "Content-Type: application/json; charset=utf-8");
    origin_out(o);
    if (server) line_out(o, SERVER);
    line_out(o, "X-Content-Type-Options: nosniff");      /* API.md: always (0.9 left it off its errors) */
    if (status == 405) line_out(o, "Allow: GET, POST, OPTIONS");
    line_out(o, "Connection: close"); line_out(o, "");
    buf_str(o, "{\"error\":{\"code\":\""); buf_str(o, code); buf_str(o, "\",\"message\":\"");
    json_text(o, (const uint8_t *)msg, strlen(msg), (size_t)-1);
    buf_str(o, "\"}}\r\n");
    return status;
}

static const char *const MSG_MISSING = "missing required parameter: provide q (full-text) or filter (Boolean)";
static const char *const MSG_BADQ = "invalid characters in query";
static const char *const MSG_MODE = "unknown mode; supported: bm25";
static const char *const MSG_VECTOR = "mode=vector is not supported; use mode=bm25";
static const char *const MSG_HYBRID = "mode=hybrid is not supported; use mode=bm25";
static const char *const MSG_FILTER = "this index has no typed columns: filter needs an index loaded from a CuttleDB snapshot";
static const char *const MSG_FMATCH = "use q with filter, not match";

static int health(const Api *a, Buf *o)
{
    ok_head(o, "Content-Type: application/json; charset=utf-8", "Cache-Control: no-store");
    buf_str(o, "{\"status\":\"ok\",\"service\":\"cuttlesearch\",\"version\":\"" CS_VERSION "\",");
    buf_str(o, "\"engine\":\"Trine " TRINE_RELEASE "\"");
    int n = 0;
    for (int i = 0; i < a->ncol; i++) if (a->col[i].follow)     /* Is each table followed */
        buf_fmt(o, "%s\"%s\":\"%s\"", n++ ? "," : ",\"follows\":{", a->col[i].name, follow_state(a->col[i].follow));
    buf_str(o, n ? "}}\r\n" : "}\r\n");
    return 200;
}

static int llms(Buf *o)
{
    static const char *const L[] = {
        "# CuttleSearch", "",
        "> Open-source search infrastructure: full-text BM25 ranking over a small, hardened, read-only HTTP/JSON API. Zero external dependencies.", "",
        "CuttleSearch indexes documents offline and serves ranked search over them. Humans and LLM agents are first-class clients of the same open API. The HTTP surface is read-only, so it is safe to expose publicly.", "",
        "## Live data", "",
        "- [Search API](/search?q=): Ranked search over the live index. GET or POST. q is a full-text (BM25) query; match, which may be used instead of q, is the phrase grammar (quoted phrases, each optionally followed by * for a prefix, OR'd); filter is an optional Boolean expression (AND/OR, parentheses, = != < <= > >= comparisons) over the typed columns of an index loaded from a CuttleDB snapshot, addressed by column number; index optionally selects a named collection (default index when absent or unknown; the response echoes the index that answered); k is optional (max results, default 10). Returns JSON with total and a hits array; each hit has id, score, and text (a snippet of the matched document).",
        "- [Health](/health): Liveness probe. Returns JSON status ok plus service name and version.",
        "- [MCP manifest](/mcp.json): Machine-readable tool descriptor for MCP-aware agents. Describes the search tool and its input schema.", "",
        "## Notes", "",
        "- All endpoints are read-only; no endpoint mutates the underlying index.",
        "- Responses are JSON (application/json) except this discovery file.",
        "- Served by CuttleSearch (https://github.com/mikedconcepcion/CuttleSearch)." };
    ok_head(o, "Content-Type: text/plain; charset=utf-8", "Cache-Control: public, max-age=300");
    for (size_t i = 0; i < sizeof L / sizeof *L; i++) line_out(o, L[i]);
    return 200;
}

static int mcp(Buf *o)
{
    ok_head(o, "Content-Type: application/json; charset=utf-8", "Cache-Control: public, max-age=300");
    buf_str(o, "{\"name\":\"cuttlesearch\",\"version\":\"" CS_VERSION "\","
        "\"description\":\"Read-only full-text BM25 search over a pre-built index.\","
        "\"tools\":[{\"name\":\"search\","
        "\"description\":\"Run a ranked full-text search and return matching documents with id, score, and a text snippet of each match. Pass q for full-text (BM25), or match for the phrase grammar. filter is an optional Boolean expression over the typed columns of an index loaded from a CuttleDB snapshot; with q it selects the rows q ranks.\","
        "\"endpoint\":\"/search\",\"method\":\"GET\","
        "\"inputSchema\":{\"type\":\"object\","
        "\"properties\":{\"q\":{\"type\":\"string\",\"description\":\"The full-text search query (BM25). Optional if match or filter is given.\"},"
        "\"match\":{\"type\":\"string\",\"description\":\"The phrase grammar: quoted phrases, each optionally followed by * for a prefix, OR'd. Use instead of q.\"},"
        "\"filter\":{\"type\":\"string\",\"description\":\"A Boolean filter expression over indexed columns (AND/OR, parentheses, and = != < <= > >= comparisons; column-index addressed). For an index loaded from a CuttleDB snapshot; with q, it selects the rows q ranks.\"},"
        "\"k\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":100,\"default\":10,\"description\":\"Max results.\"},"
        "\"index\":{\"type\":\"string\",\"default\":\"default\",\"description\":\"Which named index (collection) to search. Absent or unknown falls back to the default index; the response echoes the index that answered.\"},"
        "\"mode\":{\"type\":\"string\",\"enum\":[\"bm25\"],\"default\":\"bm25\",\"description\":\"Retrieval mode; only bm25 is live in this binary.\"}},"
        "\"anyOf\":[{\"required\":[\"q\"]},{\"required\":[\"match\"]},{\"required\":[\"filter\"]}]}}],"
        "\"transport\":{\"http\":{\"baseUrl\":\"/\"},"
        "\"jsonrpc\":\"Not served: call the search tool over HTTP at /search.\"}}\r\n");
    return 200;
}

static int preflight(Buf *o)
{
    line_out(o, "HTTP/1.1 204 No Content"); origin_out(o);
    line_out(o, "Access-Control-Allow-Methods: GET, POST, OPTIONS");
    line_out(o, "Access-Control-Allow-Headers: Content-Type, Authorization");
    line_out(o, "Access-Control-Max-Age: 86400"); line_out(o, "Connection: close"); line_out(o, "");
    return 204;
}

/* ---- /search ----------------------------------------------------------- */
static int hexv(char c)
{ return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* '+' is a space and %XX a byte (a '%' without two hex digits stays); then control bytes, '\' and, unless
 * keep_quote, '"' are dropped (API.md). out holds at least n bytes. */
static size_t decode(const char *s, size_t n, char *out, int keep_quote, int nodecode)
{
    size_t m = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!nodecode && c == '+') c = ' ';
        else if (!nodecode && c == '%' && i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) {
            c = (unsigned char)(hexv(s[i + 1]) * 16 + hexv(s[i + 2]));
            i += 2;
        }
        if (c < 0x20 || c == 0x7F || c == '\\' || (c == '"' && !keep_quote)) continue;
        out[m++] = (char)c;
    }
    return m;
}

typedef struct { const char *s; size_t n; } Span;

static int key_is(Span k, const char *name) { return k.n == strlen(name) && !memcmp(k.s, name, k.n); }

static int search(const Api *a, const char *line, size_t len, size_t at, Buf *o)
{
    Span q = { 0 }, match = { 0 }, index = { 0 }, filt = { 0 };
    int haveq = 0, havem = 0, havef = 0, mode = 0;             /* mode: 0 bm25, 1 vector, 2 hybrid, 3 unknown */
    long k = 10;
    /* A value longer than its cap is cut there and the parameters after it are still read (step 3b's rule, kept
     * in 3d). 0.9 read nothing more after such a value: its scanner stopped inside the value and its reader of
     * the next parameter went on only from a '&'. The control http-stoplong does as 0.9 did. */
    int ended = 0;
    for (size_t i = at; ; ) {                                   /* &key=value, in any order, to the first space */
        size_t ks = i;
        while (i < len && line[i] != '=' && line[i] != '&' && line[i] != ' ') i++;
        Span key = { line + ks, i - ks };
        if (i < len && line[i] == '=') {
            size_t vs = ++i;
            while (i < len && line[i] != '&' && line[i] != ' ') i++;
            Span v = { line + vs, i - vs };
            if (key_is(key, "q")) {
                if (v.n > VALUE_CAP + 1) { v.n = VALUE_CAP + 1; ended = a->stoplong; }
                if (memchr(v.s, '"', v.n) || memchr(v.s, '\\', v.n)) return error(o, 400, "bad_request", MSG_BADQ, 0);
                if (v.n) { q = v; haveq = 1; }                  /* q= is absent, not an error (API.md) */
            } else if (key_is(key, "match")) {
                if (v.n > VALUE_CAP + 1) { v.n = VALUE_CAP + 1; ended = a->stoplong; }   /* q's rule */
                if (v.n) { match = v; havem = 1; }
            } else if (key_is(key, "filter")) {
                if (v.n) { filt = v; havef = 1; }                /* empty: no change (0.9) */
                if (v.n > VALUE_CAP + 1) { filt.n = VALUE_CAP + 1; ended = a->stoplong; }
            } else if (key_is(key, "k")) {
                long kv = 0; size_t d = 0;                      /* up to four digits; junk after them skipped (0.9) */
                while (d < v.n && d < 4 && v.s[d] >= '0' && v.s[d] <= '9') kv = kv * 10 + (v.s[d++] - '0');
                k = !d || kv < 1 ? 10 : kv > 100 ? 100 : kv;
            } else if (key_is(key, "mode")) {
                if (v.n > MODE_CAP) { v.n = MODE_CAP; ended = a->stoplong; }
                mode = v.n == 4 && !memcmp(v.s, "bm25", 4) ? 0 : v.n == 6 && !memcmp(v.s, "vector", 6) ? 1
                     : v.n == 6 && !memcmp(v.s, "hybrid", 6) ? 2 : 3;
            } else if (key_is(key, "index")) {
                if (v.n > INDEX_CAP) { v.n = INDEX_CAP; ended = a->stoplong; }
                if (v.n) index = v;                     /* empty: no change (0.9) */
            }
        }
        while (i < len && line[i] != '&' && line[i] != ' ') i++;  /* a key with no '=': skipped */
        if (!ended && i < len && line[i] == '&') { i++; continue; }
        break;
    }
    if (!haveq && !havem && !havef) return error(o, 400, "bad_request", MSG_MISSING, 0);
    if (haveq && havem) return error(o, 400, "bad_request", "use q or match, not both", 0);
    if (mode == 1) return error(o, 501, "not_implemented", MSG_VECTOR, 1);
    if (mode == 2) return error(o, 501, "not_implemented", MSG_HYBRID, 1);
    if (mode == 3) return error(o, 400, "bad_request", MSG_MODE, 0);
    if (havef && havem) return error(o, 400, "bad_request", MSG_FMATCH, 0);

    const Collection *c = &a->col[0];
    for (int i = 1; i < a->ncol && index.n; i++)
        if (strlen(a->col[i].name) == index.n && !memcmp(a->col[i].name, index.s, index.n)) c = &a->col[i];
    Span raw = haveq ? q : match;
    char text[VALUE_CAP + 1];
    size_t tn = decode(raw.s, raw.n, text, !haveq, a->nodecode);
    if (havef) {                /* step 3c: 0.9's filter path, CuttleDB's BSEARCH; q, when there, is its scoring atom */
        if (c->hid < 0) return error(o, 400, "bad_request", MSG_FILTER, 0);
        static FilterHits fh;                                   /* one request at a time (net.c) */
        filter_run(c->hid, k, text, tn, filt.s, filt.n, a->noparen, &fh);
        ok_head(o, "Content-Type: application/json; charset=utf-8", "Cache-Control: no-store");
        buf_str(o, "{\"query\":\"");
        json_text(o, (const uint8_t *)text, tn, (size_t)-1);
        buf_fmt(o, "\",\"k\":%ld,\"index\":\"", k);
        json_text(o, (const uint8_t *)c->name, strlen(c->name), (size_t)-1);
        buf_fmt(o, "\",\"mode\":\"filter\",\"took_ms\":0,\"total\":%ld,\"hits\":[", fh.n);
        for (long j = 0; j < fh.n; j++) {
            long row = fh.id[j] < c->nrows ? fh.id[j] : -1;        /* a snapshot's rowids are its slots */
            buf_fmt(o, "%s{\"id\":%ld,\"score\":", j ? "," : "", fh.id[j]);
            if (a->score4) buf_fmt(o, "%.4f", atof(fh.score[j])); else buf_str(o, fh.score[j]);
            buf_str(o, ",\"text\":\"");
            if (row >= 0) json_text(o, c->body[row], c->blen[row], TEXT_CAP);
            buf_str(o, "\"}");
        }
        buf_str(o, "]}\r\n");
        return 200;
    }
    Hits h;
    char err[200];
    if (query_run(c->q, haveq ? 'Q' : 'M', text, tn, k, &h, err, sizeof err)) {
        char msg[260];
        snprintf(msg, sizeof msg, "%s: %s", haveq ? "invalid query" : "invalid match", err);
        return error(o, 400, "bad_request", msg, 0);
    }
    ok_head(o, "Content-Type: application/json; charset=utf-8", "Cache-Control: no-store");
    buf_str(o, "{\"query\":\"");
    json_text(o, (const uint8_t *)text, tn, (size_t)-1);
    buf_fmt(o, "\",\"k\":%ld,\"index\":\"", k);
    json_text(o, (const uint8_t *)c->name, strlen(c->name), (size_t)-1);
    buf_fmt(o, "\",\"mode\":\"bm25\",\"took_ms\":0,\"total\":%ld,\"hits\":[", h.rows);
    for (long j = 0; j < h.rows; j++) {
        long r = a->reverse ? h.rows - 1 - j : j;
        long row = row_of(c, h.rowid[r]);
        buf_fmt(o, "%s{\"id\":%lld,\"score\":%.4f,\"text\":\"", j ? "," : "", (long long)h.rowid[r],
                (double)h.score[r] / 17592186044416.0);          /* Q44: / 2^44 */
        if (row >= 0) json_text(o, c->body[row], c->blen[row], TEXT_CAP);
        buf_str(o, "\"}");
    }
    buf_str(o, "]}\r\n");
    return 200;
}

/* ---- routing: 0.9's, prefix for prefix ---------------------------------- */
static int starts(const char *line, size_t len, const char *p) { size_t n = strlen(p); return len >= n && !memcmp(line, p, n); }
static int route(const char *line, size_t len, const char *p, char next)    /* p, then `next` (or a space) */
{
    size_t n = strlen(p);
    return starts(line, len, p) && len > n && (line[n] == ' ' || (next && line[n] == next));
}

void api_newest(const Api *a)
{
    for (int i = 0; i < a->ncol; i++) if (a->col[i].follow) follow_take(a->col[i].follow, &a->col[i]);
}

int api_reply(const Api *a, const char *line, size_t len, int too_long, Buf *out)
{
    ORIGIN = a->origin;
    api_newest(a);
    if (too_long || len > LINE_CAP) return error(out, 413, "payload_too_large", "request line too large", 0);
    if (starts(line, len, "OPTIONS ")) return preflight(out);
    if (!starts(line, len, "GET ") && !starts(line, len, "POST ")) return error(out, 405, "method_not_allowed", "method not allowed", 0);
    if (route(line, len, "GET /health", 0)) return health(a, out);
    if (route(line, len, "GET /llms.txt", 0)) return llms(out);
    if (route(line, len, "GET /mcp.json", 0)) return mcp(out);
    size_t at = route(line, len, "GET /search", '?') ? 11 : route(line, len, "POST /search", '?') ? 12 : 0;
    if (!at) return error(out, 404, "not_found", "No such route.", 0);
    if (line[at] != '?') return error(out, 400, "bad_request", MSG_MISSING, 0);   /* no query string */
    return search(a, line, len, at + 1, out);
}
