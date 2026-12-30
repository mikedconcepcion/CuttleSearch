"""`filter=` answers as the shipped CuttleSearch 0.9 did.

    python -I host/filter_check.py [f1 f2 f3 f4]      (after sh host/build.sh)      exit 0 when all pass

F1  the fixed cases: 0.9's status line and body, byte for byte, or the body listed in DIFF40 with its reason
F2  2,000 seeded random requests on a table where no two rows tie on a text score: every reply 0.9's
F3  the rules new in 1.0, each with a case
F4  the controls: filter-noparen must fail F1 or F2, filter-score4 must fail F1
0.9's answers are host/fixtures/filter09.json, recorded by host/filter09.py from the shipped 0.9 server."""
import hashlib
import json
import os
import re
import socket
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import filtercases as fc  # noqa: E402
import ports  # noqa: E402

FIX = os.path.join(HERE, "fixtures")
HOST = os.path.join(HERE, "..", "build", "cuttlesearch-host.exe")
if not os.path.exists(HOST):
    HOST = HOST[:-4]
ROWS = os.path.join(FIX, "plain.rows")           # a rows-file index: one row, for F3


class Server:
    def __init__(self, control=None, host=None, origin="any"):
        """origin: --allow-origin's value; `any` is 0.9's header, None leaves the option out."""
        cmd = [host or HOST, "snap:" + os.path.join(FIX, "small.snap"), "--http", "0", "--index",
               "b=snap:" + os.path.join(FIX, "tiefree.snap"), "--index", "plain=" + ROWS,
               "--index", "none=snap:" + os.path.join(FIX, "empty.snap")]
        if control:
            cmd += ["--control", control]
        if origin:
            cmd += ["--allow-origin", origin]
        self.p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        ready, listening = self.p.stdout.readline().split(), self.p.stdout.readline().split()
        if not ready or ready[0] != b"ready" or not listening or listening[0] != b"listening":
            self.p.kill()
            raise RuntimeError("the host did not start: %s" % self.p.stderr.read().decode(errors="replace")[:300])
        self.port = int(listening[2])

    def get(self, target):
        """-> (status line, body bytes)"""
        s = ports.connect(self.port)
        try:
            s.sendall(b"GET /search?" + target.encode("latin-1") + b" HTTP/1.1\r\nHost: t\r\n\r\n")
            s.shutdown(socket.SHUT_WR)
            b = b""
            while True:
                d = s.recv(65536)
                if not d:
                    break
                b += d
        finally:
            s.close()
        head, _, body = b.partition(b"\r\n\r\n")
        return head.split(b"\r\n")[0].decode("latin-1"), body

    def close(self):
        self.p.kill()
        self.p.wait()


# CuttleDB on Trine ranks rows that tie on a text score by row, ascending (its difference 40); 0.9 leaves them in
# the order of msvcrt's qsort. host/fixtures/diff40.json lists the fixed cases this touches on the small table, each
# with its reason and the body this host must give.
DIFF40 = {e["case"]: e["body"] for e in json.load(open(os.path.join(FIX, "diff40.json")))["cases"]}


# Replies whose words 1.0.0 changed: 0.9 announced modes that are not coming.
WORDS = [("mode=%s is not yet available in this binary; it is proven in the reference engine and lands on the "
          "roadmap. Use mode=bm25." % m, "mode=%s is not supported; use mode=bm25" % m) for m in ("vector", "hybrid")] + \
        [("unknown mode; supported: bm25 (live), vector and hybrid (roadmap)", "unknown mode; supported: bm25")]


def now(body):
    for old, new in WORDS: body = body.replace(old, new)
    return body


def then(reply):
    """Our reply in 0.9's words, for what is kept of 0.9 as a hash; None when it still has the old words."""
    for old, new in WORDS:
        if old.encode() in reply: return None
        reply = reply.replace(b'"' + new.encode() + b'"', b'"' + old.encode() + b'"')
    return reply


def diff40(case, body):
    return DIFF40.get(case) == body.decode("latin-1")


def f1(srv, ref, show=True):
    fails, d40 = [], 0
    for e in ref["fixed"]:
        st, body = srv.get(e["case"])
        if st == e["status"] and body.decode("latin-1") == now(e["body"]):
            continue
        if st == e["status"] and diff40(e["case"], body):
            d40 += 1
            continue
        fails.append((e["case"], st, body.decode("latin-1"), e["status"], e["body"]))
    if show:
        for c, st, b, st9, b9 in fails[:40]:
            print("    F1 differs: %s\n        0.9  %s %s\n        here %s %s" % (c[:100], st9, b9[:700], st, b[:700]))
    return len(ref["fixed"]), len(fails), d40


def f2(srv, ref, show=True):
    cases = fc.random_cases(ref["random"]["seed"], ref["random"]["n"])
    fails = []
    for c, want in zip(cases, ref["random"]["sha"]):
        st, body = srv.get(c)
        if hashlib.sha256(st.encode("latin-1") + b"\n" + body).hexdigest()[:24] != want:
            fails.append((c, st, body))
    if show:
        for c, st, b in fails[:10]:
            print("    F2 differs: %s\n        here %s %s" % (c[:300], st, b[:300]))
    return len(cases), len(fails)


def err(reply, status, message):
    st, body = reply
    try:
        o = json.loads(body.decode("utf-8"))
    except ValueError:
        return False
    return st.startswith("HTTP/1.1 %d " % status) and o.get("error", {}).get("message") == message


def f3(srv):
    NOCOL = "this index has no typed columns: filter needs an index loaded from a CuttleDB snapshot"
    checks = [
        ("filter on a rows-file index: 400", err(srv.get("filter=2%3E6&index=plain"), 400, NOCOL)),
        ("q and filter on a rows-file index: 400", err(srv.get("q=fox&filter=2%3E6&index=plain"), 400, NOCOL)),
        ("match with filter: 400", err(srv.get("match=%22fox%22&filter=2%3E6"), 400, "use q with filter, not match")),
        ("mode before filter", err(srv.get("filter=2%3E6&mode=xyz"), 400,
                                   "unknown mode; supported: bm25")),
        ("mode before filter, on a rows-file index",
         srv.get("filter=2%3E6&mode=vector&index=plain")[0].startswith("HTTP/1.1 501")),
        ("an index with no table: 200, no hits",
         srv.get("filter=2%3E6&index=none") == ("HTTP/1.1 200 OK",
                 b'{"query":"","k":10,"index":"none","mode":"filter","took_ms":0,"total":0,"hits":[]}\r\n')),
    ]
    for q, mode in (("q=brown", "bm25"), ("match=%22brown%22", "bm25"), ("q=amber&index=b", "bm25")):
        st, body = srv.get(q)
        try:
            o = json.loads(body.decode("utf-8"))
        except ValueError:
            o = {}
        checks.append(("%s on a snapshot index finds rows, mode %s" % (q, mode),
                       st == "HTTP/1.1 200 OK" and o.get("mode") == mode and o.get("total", 0) > 0
                       and all(isinstance(h["id"], int) and h["text"] for h in o["hits"])))
    st, body = srv.get("q=brown")
    ids = sorted(h["id"] for h in json.loads(body.decode("utf-8"))["hits"])
    checks.append(("q=brown finds the small table's rows 0, 2 and 6, by their slots", ids == [0, 2, 6]))
    for name, ok in checks:
        if not ok:
            print("    F3 fails: " + name)
    return len(checks), sum(1 for _, ok in checks if not ok)


def main():
    want = set(sys.argv[1:]) or {"f1", "f2", "f3", "f4"}
    ref = json.load(open(os.path.join(FIX, "filter09.json")))
    bad = 0
    srv = Server()
    try:
        if "f1" in want:
            n, nf, d40 = f1(srv, ref)
            print("F1  %d fixed cases: %d as 0.9 byte for byte, %d by difference 40 as listed, %d failed -> %s"
                  % (n, n - nf - d40, d40, nf, "PASS" if not nf else "FAIL"))
            bad += nf > 0
        if "f2" in want:
            n, nf = f2(srv, ref)
            print("F2  %d random requests: %d differ from 0.9 -> %s" % (n, nf, "PASS" if not nf else "FAIL"))
            bad += nf > 0
        if "f3" in want:
            n, nf = f3(srv)
            print("F3  %d cases of the rules new here, %d failed -> %s" % (n, nf, "PASS" if not nf else "FAIL"))
            bad += nf > 0
    finally:
        srv.close()
    if "f4" in want:
        for control, gates in (("filter-noparen", "F1 or F2"), ("filter-score4", "F1")):
            srv = Server(control)
            try:
                _, nf1, _ = f1(srv, ref, show=False)
                nf2 = f2(srv, ref, show=False)[1] if control == "filter-noparen" else 0
            finally:
                srv.close()
            caught = nf1 + nf2 > 0
            print("F4  control %s: F1 %d failed, F2 %d differ -> %s (it must fail %s)"
                  % (control, nf1, nf2, "caught" if caught else "NOT CAUGHT", gates))
            bad += not caught
    print("filter_check: PASS" if not bad else "filter_check: FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
