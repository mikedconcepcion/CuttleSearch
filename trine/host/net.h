/* CuttleSearch: the sockets. One thread answers; it waits for no connection:
 * up to 256 are open at once, each having its request read (the request line and up to 100 header lines, whole
 * within 10 seconds and with no pause over 5), its reply sent, or its remaining bytes drained (at most 64 KB or
 * 1 s, so an unread POST body does not reset it). With 256 open, a new one closes the longest-reading one. */
#ifndef NET_H
#define NET_H

#include "api.h"

/* Listens on addr:port (port 0: a free one) and prints `listening <addr> <port>`; serves until the process ends.
 * Returns only if it cannot listen: -1. */
int net_serve(const Api *a, const char *addr, int port);

#endif
