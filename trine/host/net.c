/* CuttleSearch: the sockets (net.h). Winsock on Windows, BSD sockets elsewhere.
 * One thread, asleep in select over the listener and every open connection; no connection is
 * waited for, so a slow one delays nobody. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L     /* clock_gettime and the socket calls under -std=c11 */
#endif
#include "net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define FD_SETSIZE 512                  /* before winsock2.h: select's sets hold MAXC and the listener */
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#define SHUT_WR SD_SEND
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#endif

#define LINE_CAP   8192         /* a longer request line: 413 */
#define HEAD_LINES 100          /* header lines read, at most (0.9) */
#define HEAD_BYTES 65536        /* header bytes read, at most */
#define RECV_MS    5000         /* the longest pause inside a request */
#define REQ_MS     10000        /* a request is whole this long after its connection */
#define SEND_MS    5000         /* a reply of which no byte is taken this long is given up */
#define MAXC       256          /* connections open at once */
#define DRAIN_MAX  65536        /* after the reply: bytes drained, at most */
#define DRAIN_MS   1000
#define QUIET_MS   100          /* the drain ends after this long with no byte */

static unsigned long long now_ms(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000 + (unsigned long long)t.tv_nsec / 1000000;
#endif
}

static void nonblock(sock_t s)
{
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
}

static int would_block(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

/* A connection is in one of three states, and none of them is waited for. */
enum { C_READ, C_SEND, C_DRAIN };
typedef struct {
    sock_t s;
    int st;
    unsigned long long t0, quiet;       /* when the state began; when a byte last moved */
    char *line;                         /* the request line: LINE_CAP + 2 bytes of it kept */
    long len, hl, budget;               /* its full length; the header line being read; header bytes left */
    int in_head, nhead, last;           /* header lines are being read; how many were; the line's last byte */
    char *out;                          /* the reply */
    size_t out_n, out_at;
    long drained;
} Conn;

static void line_done(Conn *c)          /* the request line without its CR (a longer line is too long either way) */
{
    if (c->len <= LINE_CAP + 2 && c->len && c->line[c->len - 1] == '\r') c->len--;
}

/* The next bytes of a request, read as before: a line of at most LINE_CAP * 64 bytes, then up
 * to HEAD_LINES header lines of HEAD_BYTES in all, to the blank one. 1: the request is whole. */
static int feed(Conn *c, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        char ch = b[i];
        if (!c->in_head) {
            if (ch != '\n') {
                if (c->len < LINE_CAP + 2) c->line[c->len] = ch;
                if (++c->len < LINE_CAP * 64L) continue;
                return 1;                                   /* that long: answered with nothing more read */
            }
            line_done(c);
            c->in_head = 1; c->nhead = 0; c->hl = 0; c->budget = HEAD_BYTES;
            continue;
        }
        if (ch != '\n') {
            c->last = ch;
            if (++c->hl < c->budget) continue;
            return 1;                                       /* the header bytes are spent */
        }
        long hl = c->hl;
        if (hl <= LINE_CAP && hl && c->last == '\r') hl--;
        if (hl <= 0) return 1;                              /* the blank line */
        c->budget -= hl + 2; c->hl = 0;
        if (++c->nhead == HEAD_LINES || c->budget <= 0) return 1;
    }
    return 0;
}

static void conn_free(Conn *c)
{
    close_sock(c->s);
    free(c->line); free(c->out);
}

/* What is left of the reply, as far as the socket takes it now; then the client's remaining bytes are drained.
 * -1: the connection is gone. */
static int push(Conn *c, unsigned long long now)
{
    while (c->out_at < c->out_n) {
        size_t left = c->out_n - c->out_at;
        int put = (int)send(c->s, c->out + c->out_at, left > 65536 ? 65536 : (int)left, 0);
        if (put <= 0) return would_block() ? 0 : -1;
        c->out_at += (size_t)put; c->quiet = now;
    }
    shutdown(c->s, SHUT_WR);
    c->st = C_DRAIN; c->t0 = c->quiet = now; c->drained = 0;
    return 0;
}

static int reply(const Api *a, Conn *c, Buf *out, unsigned long long now)
{
    int too_long = c->len > LINE_CAP;
    out->n = 0;
    api_reply(a, c->line, too_long ? 0 : (size_t)c->len, too_long, out);
    if (!(c->out = malloc(out->n + 1))) return -1;
    memcpy(c->out, out->b, out->n);
    c->out_n = out->n; c->out_at = 0;
    c->st = C_SEND; c->t0 = c->quiet = now;
    return push(c, now);
}

/* The input ended (the client's end, an error, or a deadline): nothing sent gets no reply (0.9), a part of a
 * request is answered. -1: the connection is gone. */
static int ended(const Api *a, Conn *c, Buf *out, unsigned long long now)
{
    if (!c->in_head) {
        if (!c->len) return -1;
        line_done(c);
    }
    return reply(a, c, out, now);
}

/* One step of a connection that select named. -1: the connection is gone. */
static int serve(const Api *a, Conn *c, Buf *out, unsigned long long now)
{
    static char b[4096];
    if (c->st == C_SEND) return push(c, now);
    int got = (int)recv(c->s, b, sizeof b, 0);
    if (got < 0 && would_block()) return 0;
    if (c->st == C_DRAIN) {
        if (got <= 0 || (c->drained += got) >= DRAIN_MAX) return -1;
        c->quiet = now;
        return 0;
    }
    if (got <= 0) return ended(a, c, out, now);
    c->quiet = now;
    return feed(c, b, got) ? reply(a, c, out, now) : 0;
}

static unsigned long long least(unsigned long long x, unsigned long long y) { return x < y ? x : y; }

/* When the connection's state runs out: a request whole within REQ_MS and with no pause over RECV_MS, a reply
 * of which no byte is taken for SEND_MS, the drain's DRAIN_MS and QUIET_MS. */
static unsigned long long due(const Api *a, const Conn *c)
{
    if (c->st == C_READ) return a->nodeadline ? c->quiet + RECV_MS : least(c->t0 + REQ_MS, c->quiet + RECV_MS);
    if (c->st == C_SEND) return c->quiet + SEND_MS;
    return least(c->t0 + DRAIN_MS, c->quiet + QUIET_MS);
}

int net_serve(const Api *a, const char *addr, int port)
{
#ifdef _WIN32
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd)) return -1;
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    sock_t ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == BAD_SOCK) return -1;
    int one = 1;
#ifdef _WIN32
    setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);
#else
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, addr, &sa.sin_addr) != 1) { close_sock(ls); return -1; }
    if (bind(ls, (struct sockaddr *)&sa, sizeof sa) || listen(ls, 64)) { close_sock(ls); return -1; }
    socklen_t sl = sizeof sa;
    getsockname(ls, (struct sockaddr *)&sa, &sl);
    printf("listening %s %d\n", addr, ntohs(sa.sin_port));
    fflush(stdout);
    nonblock(ls);
    static Conn cs[MAXC];
    int n = 0, cap = a->one ? 1 : MAXC;                     /* control http-one: one connection at a time */
    Buf out = { 0 };
    for (;;) {
        api_newest(a);
        unsigned long long now = now_ms(), wake = now + 1000;
        for (int i = 0; i < n; ) {                          /* the states that ran out */
            Conn *c = &cs[i];
            if (now >= due(a, c) && (c->st != C_READ || ended(a, c, &out, now))) { conn_free(c); cs[i] = cs[--n]; }
            else i++;
        }
        fd_set rd, wr;
        sock_t top = ls;
        FD_ZERO(&rd); FD_ZERO(&wr);
        int readers = 0;
        for (int i = 0; i < n; i++) {
            readers += cs[i].st == C_READ;
            FD_SET(cs[i].s, cs[i].st == C_SEND ? &wr : &rd);
            if (cs[i].s > top) top = cs[i].s;
            wake = least(wake, due(a, &cs[i]));
        }
        if (n < cap || (readers && !a->one)) FD_SET(ls, &rd);   /* full, none to close: the backlog waits */
        unsigned long long ms = wake > now ? wake - now : 0;
        struct timeval tv = { (long)(ms / 1000), (long)(ms % 1000) * 1000 };
        if (select((int)top + 1, &rd, &wr, NULL, &tv) <= 0) continue;
        now = now_ms();
        for (int i = 0; i < n; ) {
            Conn *c = &cs[i];
            if (FD_ISSET(c->s, c->st == C_SEND ? &wr : &rd) && serve(a, c, &out, now)) {
                conn_free(c); cs[i] = cs[--n];
            } else i++;
        }
        while (FD_ISSET(ls, &rd)) {
            sock_t s = accept(ls, NULL, NULL);
            if (s == BAD_SOCK) break;
            if (n == cap) {                                 /* full: the one that has been reading longest goes */
                int old = -1;
                for (int i = 0; i < n; i++) if (cs[i].st == C_READ && (old < 0 || cs[i].t0 < cs[old].t0)) old = i;
                if (old < 0) { close_sock(s); break; }      /* none is reading any more: the new one is refused */
                conn_free(&cs[old]); cs[old] = cs[--n];
            }
#ifndef _WIN32
            if (s >= FD_SETSIZE) { close_sock(s); continue; }
#endif
            Conn c = { .s = s, .st = C_READ, .t0 = now, .quiet = now, .line = calloc(1, LINE_CAP + 3) };
            if (!c.line) { close_sock(s); continue; }
            nonblock(s);
            cs[n++] = c;
        }
    }
}
