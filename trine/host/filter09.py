"""What the shipped CuttleSearch 0.9 answers to the filter check's requests.

    python -I host/filter09.py        needs ../bin/cuttledb-server.exe (0.9's engine, a release asset) and
                                      ../server/cuttlesearch.obin (0.9's program, at the tag v0.9.0)

Writes host/fixtures/: small.snap and tiefree.snap (the two tables of filtercases.py, saved by 0.9's own server)
and filter09.json: for each fixed case 0.9's status line and body, for the random requests the SHA-256 of each
reply (status line and body). filter_check.py compares this host with them and needs no 0.9 binary."""
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import filtercases as fc  # noqa: E402

ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
EXE = os.path.join(ROOT, "bin", "cuttledb-server.exe")
FIX = os.path.join(HERE, "fixtures")


def wire(port, lines):
    s = socket.create_connection(("127.0.0.1", port), timeout=10)
    fh = s.makefile("rb")
    out = []
    for line in lines:
        s.sendall(line.encode("utf-8") + b"\n")
        out.append(fh.readline().decode("utf-8", "replace").rstrip())
    s.close()
    return out


def get(target):
    for _ in range(600):
        try:
            s = socket.create_connection(("127.0.0.1", 8787), timeout=10)
            break
        except OSError as e:                     # out of local ports for a moment (Windows keeps closed ones 120 s)
            if getattr(e, "winerror", None) != 10048:
                raise
            time.sleep(1.0)
    s.sendall(b"GET /search?" + target.encode("latin-1") + b" HTTP/1.1\r\nHost: t\r\n\r\n")
    b = b""
    while True:
        d = s.recv(65536)
        if not d:
            break
        b += d
    s.close()
    head, _, body = b.partition(b"\r\n\r\n")
    return head.split(b"\r\n")[0].decode("latin-1"), body


def main():
    if not os.path.exists(EXE):
        sys.exit("filter09: no 0.9 engine at %s" % EXE)
    os.makedirs(FIX, exist_ok=True)
    work = tempfile.mkdtemp(prefix="filter09-")
    try:
        p = subprocess.Popen([EXE, "--port", "7790"], cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            time.sleep(1.0)
            for rows, dele, snap in ((fc.SMALL, fc.SMALL_DELETE, "index.snap"),
                                     (fc.tiefree(), fc.TIEFREE_DELETE, "index_b.snap")):
                bad = [r for r in wire(7790, fc.wire_lines(rows, dele, snap)) if not r.startswith("+OK")]
                if bad:
                    sys.exit("filter09: 0.9 refused a line: %r" % bad[:3])
        finally:
            p.kill(); p.wait()
        shutil.copy(os.path.join(work, "index.snap"), os.path.join(FIX, "small.snap"))
        shutil.copy(os.path.join(work, "index_b.snap"), os.path.join(FIX, "tiefree.snap"))
        shutil.copy(os.path.join(ROOT, "server", "cuttlesearch.obin"), work)
        p = subprocess.Popen([EXE, "cuttlesearch.obin"], cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            time.sleep(1.5)
            fixed = []
            for c in fc.fixed_cases():
                st, body = get(fc.cut_long(c))
                fixed.append({"case": c, "status": st, "body": body.decode("latin-1")})
            sha = []
            for c in fc.random_cases():
                st, body = get(fc.cut_long(c))
                sha.append(hashlib.sha256(st.encode("latin-1") + b"\n" + body).hexdigest()[:24])
        finally:
            p.kill(); p.wait()
    finally:
        shutil.rmtree(work, ignore_errors=True)
    json.dump({"from": "CuttleSearch 0.9.0 (bin/cuttledb-server.exe, server/cuttlesearch.obin)", "fixed": fixed,
               "random": {"seed": 3, "n": len(sha), "sha": sha}},
              open(os.path.join(FIX, "filter09.json"), "w"), indent=0)
    print("filter09: %d fixed cases, %d random requests, from 0.9; fixtures in %s" % (len(fixed), len(sha), FIX))


if __name__ == "__main__":
    main()
