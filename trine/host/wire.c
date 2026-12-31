/* A connection to a running CuttleDB (wire.h). Winsock on Windows, BSD sockets elsewhere. */
#include "wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#define MSG_NOSIGNAL 0
static int in_progress(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
static int would_block(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
static void nonblock(sock_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
static int in_progress(void) { return errno == EINPROGRESS; }
static int would_block(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
static void nonblock(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

#define CONNECT_MS 3000
#define ANSWER_MS  30000
#define SEND_MS    10000
#define LINE_MAX_B ((size_t)256 << 20)  /* a longer answer is not CuttleDB's */

struct Wire {
    sock_t s;
    char *b;                            /* what arrived: [at, n) is not handed out yet, [at, seen) has no line end */
    size_t cap, at, n, seen;
};

int wire_comma;

/* 1: ready to read (or, wr, to write); 0: not within ms; -1: an error. */
static int ready(sock_t s, int wr, int ms)
{
#ifdef _WIN32
    fd_set f, x;
    FD_ZERO(&f); FD_SET(s, &f);
    FD_ZERO(&x); FD_SET(s, &x);         /* a refused connect is told here */
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    int r = select(0, wr ? NULL : &f, wr ? &f : NULL, wr ? &x : NULL, &tv);
    return r <= 0 ? r : FD_ISSET(s, &f) ? 1 : -1;
#else
    struct pollfd p = { .fd = s, .events = wr ? POLLOUT : POLLIN };
    int r = poll(&p, 1, ms);
    return r < 0 ? (errno == EINTR ? 0 : -1) : r > 0;
#endif
}

static sock_t dial(const char *host, const char *port)
{
    struct addrinfo want, *all = NULL;
    memset(&want, 0, sizeof want);
    want.ai_family = AF_INET; want.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &want, &all)) return BAD_SOCK;
    sock_t s = BAD_SOCK;
    for (struct addrinfo *a = all; a && s == BAD_SOCK; a = a->ai_next) {
        if ((s = socket(a->ai_family, a->ai_socktype, a->ai_protocol)) == BAD_SOCK) continue;
        nonblock(s);
        int e = 0;
        socklen_t el = sizeof e;
        if (connect(s, a->ai_addr, (socklen_t)a->ai_addrlen) &&
            (!in_progress() || ready(s, 1, CONNECT_MS) != 1 ||
             getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&e, &el) || e)) { close_sock(s); s = BAD_SOCK; }
    }
    freeaddrinfo(all);
    int one = 1;
    if (s != BAD_SOCK) setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    return s;
}

Wire *wire_open(const char *host, const char *port, const char *token, char *err, size_t errn)
{
#ifdef _WIN32
    static WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd)) { snprintf(err, errn, "no sockets on this system"); return NULL; }
#endif
    sock_t s = dial(host, port);
    if (s == BAD_SOCK) { snprintf(err, errn, "no CuttleDB answers at %s:%s", host, port); return NULL; }
    Wire *w = calloc(1, sizeof *w);
    if (!w) { close_sock(s); snprintf(err, errn, "out of host memory"); return NULL; }
    w->s = s;
    if (token && *token) {
        char line[600], *a;
        long n = -1;
        if ((size_t)snprintf(line, sizeof line, "AUTH %s", token) < sizeof line) n = wire_ask(w, line, &a);
        if (n < 3 || strncmp(a, "+OK", 3)) {
            snprintf(err, errn, "CuttleDB at %s:%s does not take the password in CUTTLEDB_TOKEN", host, port);
            wire_close(w);
            return NULL;
        }
    }
    return w;
}

void wire_close(Wire *w)
{
    if (!w) return;
    close_sock(w->s);
    free(w->b); free(w);
}

int wire_send(Wire *w, const char *line)
{
    size_t n = strlen(line);
    char *b = malloc(n + 1);
    if (!b) return -1;
    memcpy(b, line, n); b[n++] = '\n';
    size_t at = 0;
    while (at < n) {
        int k = (int)send(w->s, b + at, (int)(n - at), MSG_NOSIGNAL);
        if (k > 0) at += (size_t)k;
        else if (!would_block() || ready(w->s, 1, SEND_MS) != 1) break;
    }
    free(b);
    return at == n ? 0 : -1;
}

long wire_line(Wire *w, char **line, int ms)
{
    for (;;) {
        char *e = w->n > w->seen ? memchr(w->b + w->seen, '\n', w->n - w->seen) : NULL;
        if (e) {
            char *s = w->b + w->at;
            size_t len = (size_t)(e - s);
            w->at = w->seen = (size_t)(e - w->b) + 1;
            if (len && s[len - 1] == '\r') len--;
            s[len] = 0;
            *line = s;
            return (long)len;
        }
        w->seen = w->n;
        if (w->at) {                    /* what was handed out makes room */
            memmove(w->b, w->b + w->at, w->n - w->at);
            w->n -= w->at; w->seen = w->n; w->at = 0;
        }
        if (w->cap - w->n < 65536) {
            size_t cap = w->cap ? w->cap * 2 : 131072;
            char *b = cap > LINE_MAX_B ? NULL : realloc(w->b, cap);
            if (!b) return WIRE_GONE;
            w->b = b; w->cap = cap;
        }
        int r = ready(w->s, 0, ms);
        if (r <= 0) return r ? WIRE_GONE : WIRE_NONE;
        size_t room = w->cap - w->n;
        int k = (int)recv(w->s, w->b + w->n, room > 1 << 20 ? 1 << 20 : (int)room, 0);
        if (k > 0) w->n += (size_t)k;
        else if (!k || !would_block()) return WIRE_GONE;
    }
}

long wire_ask(Wire *w, const char *line, char **answer)
{
    if (wire_send(w, line)) return WIRE_GONE;
    long n = wire_line(w, answer, ANSWER_MS);
    return n < 0 ? WIRE_GONE : n;
}

int cell_next(Cells *c, Cell *out)
{
    char *p = c->p, *o = p;
    out->s = p; out->null = 0;
    while (p < c->end) {
        char ch = *p++;
        if (ch == '\\' && p < c->end) {
            char e = *p++;
            if (e == 'E') { c->p = p; return 'E'; }
            if (e == 'N') { out->null = 1; continue; }
            if (e != ',' || !wire_comma) { *o++ = e == 'n' ? '\n' : e == 'r' ? '\r' : e; continue; }
            ch = e;
        }
        if (ch == ',' || ch == ';' || (ch == ']' && p == c->end)) {
            out->n = (size_t)(o - out->s); c->p = p;
            return ch;
        }
        *o++ = ch;
    }
    c->p = p;
    return 0;
}
