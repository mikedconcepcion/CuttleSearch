"""No client holds the HTTP server, the origin header by option, a failed bind.

    python -I host/secure_check.py [--control NAME of GATES]   (after host/build.sh)

S1  while one connection sends a byte a second, 20 requests on others are each answered within 1 s
S2  that connection is ended by the server between 9 and 12 s after it connected
S3  with 256 idle connections open, a new request is answered within 1 s and one of the 256 is closed
S4  50 requests whose replies nobody reads do not delay another's request past 1 s
O1  Access-Control-Allow-Origin: none without the option, `*` with any, an origin with that origin
A control runs the gates it must fail and exits 0 when they did."""
import os
import select
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "mc"))
import filter_check as chk  # noqa: E402

bad = 0


def say(ok, what, more=""):
    global bad
    bad += not ok
    print("  %s %s%s" % ("ok  " if ok else "FAIL", what, "  [%s]" % more if more and not ok else ""))


def conn(port):
    return socket.create_connection(("127.0.0.1", port), timeout=15)


def ask(port, line=b"GET /health HTTP/1.1\r\n\r\n", wait=15.0):
    """-> (seconds, reply); the reply is b"" when none came in `wait` seconds."""
    t, s, r = time.time(), conn(port), b""
    s.settimeout(wait)
    try:
        s.sendall(line)
        while True:
            d = s.recv(65536)
            if not d:
                break
            r += d
    except OSError:
        pass
    s.close()
    return time.time() - t, r


def slow(control):
    srv = chk.Server(control)
    try:
        a, t0, stop = conn(srv.port), time.time(), []

        def trickle():
            while not stop:
                try:
                    a.sendall(b"A")
                except OSError:
                    return
                time.sleep(1.0)
        threading.Thread(target=trickle, daemon=True).start()
        time.sleep(0.3)
        took = [ask(srv.port, wait=3.0) for _ in range(20)]
        worst = max(t for t, _ in took)
        say(worst < 1.0 and all(r.startswith(b"HTTP/1.1 200") for _, r in took),
            "S1 beside a connection sending a byte a second, 20 requests are answered (the slowest %.2f s)" % worst)
        a.settimeout(max(0.1, 14.0 - (time.time() - t0)))
        try:
            while a.recv(4096):
                pass
            ended = time.time() - t0
        except OSError:
            ended = None
        stop.append(1)
        say(ended is not None and 9.0 <= ended <= 12.0, "S2 the server ends that connection 10 s after it began",
            "not ended in 14 s" if ended is None else "%.1f s" % ended)
    finally:
        srv.close()


def many(control):
    srv = chk.Server(control)
    try:
        idle = [conn(srv.port) for _ in range(256)]
        time.sleep(0.3)
        t, r = ask(srv.port, wait=3.0)
        gone = sum(1 for s in select.select(idle, [], [], 0.3)[0] if s.recv(100) == b"")
        say(t < 1.0 and r.startswith(b"HTTP/1.1 200") and gone == 1,
            "S3 with 256 idle connections open a request is answered, and one of them is closed",
            "%.2f s, %d closed, reply %r" % (t, gone, r[:20]))
        for s in idle:
            s.close()
        mute = []
        for _ in range(50):
            s = conn(srv.port)
            s.sendall(b"GET /search?q=a&k=100 HTTP/1.1\r\n\r\n")
            mute.append(s)
        t, r = ask(srv.port, wait=3.0)
        say(t < 1.0 and r.startswith(b"HTTP/1.1 200"), "S4 50 replies nobody reads delay nobody", "%.2f s" % t)
        for s in mute:
            s.close()
    finally:
        srv.close()


def origin(control):
    def header(port, line):
        r = ask(port, line)[1].split(b"\r\n\r\n")[0].split(b"\r\n")
        return [h.split(b": ", 1)[1] for h in r if h.lower().startswith(b"access-control-allow-origin:")]
    lines = [b"GET /health HTTP/1.1\r\n\r\n", b"GET /nope HTTP/1.1\r\n\r\n", b"OPTIONS /search HTTP/1.1\r\n\r\n"]
    for opt, want in ((("any" if control else None), []), ("any", [b"*"]),
                      ("https://docs.example", [b"https://docs.example"])):
        srv = chk.Server(None, None, opt)
        try:
            got = [header(srv.port, l) for l in lines]
        finally:
            srv.close()
        say(got == [want] * 3, "O1 --allow-origin %s: a 200, an error and the preflight say %s"
            % (opt or "left out", want[0].decode() if want else "no origin"), str(got))
        if control:
            return
    try:
        chk.Server(None, None, "two words")
        say(False, "O1 an origin with a space is refused at start")
    except RuntimeError:
        say(True, "O1 an origin with a space is refused at start")


GATES = {"http-one": [slow, many], "http-nodeadline": [slow], "origin-any": [origin]}
EVERY = [slow, many, origin]




def main():
    control = sys.argv[sys.argv.index("--control") + 1] if "--control" in sys.argv else None
    if control:
        if control not in GATES:
            sys.exit("secure_check.py: no control " + control)
        for g in GATES[control]:
            try:
                g(control)
            except OSError as e:                                # http-one: the backlog fills and refuses
                say(False, "%s could not finish" % g.__name__, type(e).__name__)
        print("secure_check --control %s: %d checks failed -> %s" % (control, bad, "caught" if bad else "NOT CAUGHT"))
        return 0 if bad else 1
    for g in EVERY:
        g(None)
    print("secure_check: %s" % ("PASS" if not bad else "%d FAILED" % bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
