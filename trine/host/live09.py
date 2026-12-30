"""What the shipped CuttleSearch 0.9 answers to requests that are not about `filter`.

    python -I host/live09.py        needs ../bin/cuttledb-server.exe (0.9's engine, a release asset) and
                                    ../server/cuttlesearch.obin (0.9's program, at the tag v0.9.0)

Writes host/fixtures/live09.json: for each of the seeded requests a hash of what is compared (norm, below). A
request with a value longer than what 0.9 takes of it is put to 0.9 with that value cut (filtercases.cut_long):
this host cuts and reads on, 0.9 read nothing more. live_check.py compares this host with the file and needs no
0.9 binary."""
import hashlib
import json
import os
import random
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import filter09 as f9  # noqa: E402
import filtercases as fc  # noqa: E402
import ports  # noqa: E402

N, SEED = 6000, 11
KEYS = ["q", "q", "q", "k", "mode", "index", "", "qq", "%71", "Q", "k", "query"]
VALS = ["fox", "brown+fox", "", "%", "%4", "%zz", "%C3%A9", "%FF", "%E2%82", "%00", "%0D%0A", '"', "\\", "+++", "5x",
        "-1", "0", "7", "100", "101", "0005", "99999", "bm25", "vector", "hybrid", "xyz", "BM25", "b", "default",
        "nope", "B", "fox%26k%3D1", "a=b", "caf%C3%A9"]
CAPS = [15, 16, 17, 31, 32, 33, 1023, 1024, 1025, 1026, 1030, 2000]     # at and around 0.9's caps (mode, index, q)
PATHS = ["/search", "/search", "/search", "/search", "/search", "/health", "/llms.txt", "/mcp.json", "/", "/search/",
         "/searchx", "/health?x=1", "/Search", "/mcp", "/llms.txt?", "/search?"]
METHODS = ["GET", "GET", "GET", "GET", "POST", "POST", "OPTIONS", "PUT", "DELETE", "HEAD", "get", "PATCH"]


def requests(seed=SEED, n=N):
    rng = random.Random(seed)
    out = []
    for _ in range(n):
        def value():
            if rng.random() < 0.25:
                c = rng.choice("abq")
                return (c * rng.choice(CAPS)) if rng.random() < 0.8 else ("%s+" % c) * (rng.choice(CAPS) // 2)
            return rng.choice(VALS)
        path = rng.choice(PATHS)
        ps = "&".join("%s%s%s" % (rng.choice(KEYS), rng.choice(["=", "=", "=", "=", ""]), value())
                      for _ in range(rng.randrange(0, 5)))
        target = path + ("?" + ps if ps and "?" not in path else ("&" + ps if ps else ""))
        method = rng.choice(METHODS)
        head = "".join("X-%d: %s\r\n" % (i, "y" * rng.choice([1, 40, 300]))
                       for i in range(rng.choice([0, 0, 0, 1, 5, 40])))
        # No request has a body: 0.9 does not read a POST's body, and what it leaves unread it takes for the NEXT
        # connection's request line (found in step 3d: the request after such a POST is answered 405). Its answers
        # then depend on the order of the requests, and that fault is not one to copy.
        out.append(("%s %s HTTP/1.1\r\nHost: t\r\n%s\r\n" % (method, target, head)).encode("latin-1"))
    return out


def oracle(request):
    """The request as 0.9 is asked it: every value cut to what 0.9 takes of it."""
    line, sep, rest = request.partition(b"\r\n")
    method, target, version = line.decode("latin-1").split(" ")
    path, q, query = target.partition("?")
    return ("%s %s%s%s %s" % (method, path, q, fc.cut_long(query), version)).encode("latin-1") + sep + rest


def raw(port, data):
    s = ports.connect(port)
    try:
        s.sendall(data)
        s.shutdown(socket.SHUT_WR)
        b = b""
        while True:
            d = s.recv(65536)
            if not d:
                return b
            b += d
    except OSError as e:
        return b"EXC " + type(e).__name__.encode()
    finally:
        s.close()


ECHO = re.compile(r'\{"query":"(.*?)","k":(\d+),"index":"([^"]*)","mode":"([a-z0-9]*)","took_ms":0,"total"', re.S)


def norm(reply):
    """What is compared (step 3d): the status line; the headers in order, without the Server header's
    version and without X-Content-Type-Options on an error; an error's body; a search's query, k (as a number),
    index and mode, a byte that is not UTF-8 read as U+FFFD. Not the hits of a search by q alone, and not the
    documents of /health, /llms.txt and /mcp.json."""
    head, _, body = reply.partition(b"\r\n\r\n")
    lines = head.decode("latin-1").split("\r\n")
    good = lines[0].endswith(" 200 OK") or lines[0].endswith(" 204 No Content")
    hd = [re.sub(r"CuttleSearch/[0-9a-z.\-]+", "CuttleSearch/V", h) for h in lines[1:]]
    if not good:
        hd = [h for h in hd if h != "X-Content-Type-Options: nosniff"]
    text = re.sub("\ufffd+", "\ufffd", body.decode("utf-8", "replace"))
    m = ECHO.match(text)
    if lines[0].endswith(" 200 OK"):
        text = "search %s|%d|%s|%s" % (m.group(1), int(m.group(2)), m.group(3), m.group(4)) if m else "document"
    return "\n".join([lines[0]] + hd + [text])


def digest(reply):
    return hashlib.sha256(norm(reply).encode("utf-8")).hexdigest()[:20]


def main():
    if not os.path.exists(f9.EXE):
        sys.exit("live09: no 0.9 engine at %s" % f9.EXE)
    work = tempfile.mkdtemp(prefix="live09-")
    try:
        shutil.copy(os.path.join(f9.FIX, "small.snap"), os.path.join(work, "index.snap"))
        shutil.copy(os.path.join(f9.FIX, "tiefree.snap"), os.path.join(work, "index_b.snap"))
        shutil.copy(os.path.join(f9.ROOT, "server", "cuttlesearch.obin"), work)
        p = subprocess.Popen([f9.EXE, "cuttlesearch.obin"], cwd=work, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        try:
            time.sleep(1.5)
            sha = [digest(raw(8787, oracle(r))) for r in requests()]
        finally:
            p.kill(); p.wait()
    finally:
        shutil.rmtree(work, ignore_errors=True)
    json.dump({"from": "CuttleSearch 0.9.0 (bin/cuttledb-server.exe, server/cuttlesearch.obin)", "seed": SEED,
               "n": len(sha), "sha": sha}, open(os.path.join(f9.FIX, "live09.json"), "w"), indent=0)
    print("live09: %d requests recorded from 0.9" % len(sha))


if __name__ == "__main__":
    main()
