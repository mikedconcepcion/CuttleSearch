"""Everything that is not `filter`, as the shipped CuttleSearch 0.9 answers it.

    python -I host/live_check.py [--host EXE] [--control NAME]      (after sh host/build.sh)

L1  the seeded requests of live09.py: this host's reply, as live09.norm reads it, is 0.9's recorded one
L2  run it with --host on a host from before step 3d, or with --control http-nodecode: it must fail
0.9's answers are host/fixtures/live09.json, recorded by host/live09.py from the shipped 0.9 server."""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import filter_check as chk  # noqa: E402
import live09  # noqa: E402
from ports import WSL  # noqa: E402


def main():
    host = control = None
    a = sys.argv[1:]
    while a:
        o = a.pop(0)
        if o == "--host" and a: host = os.path.abspath(a.pop(0))
        elif o == "--control" and a: control = a.pop(0)
        else: sys.exit("usage: live_check.py [--host EXE] [--control NAME]")
    ref = json.load(open(os.path.join(chk.FIX, "live09.json")))
    reqs = live09.requests(ref["seed"], ref["n"])
    srv = chk.Server(control, host)
    fails, again, worded = [], 0, 0
    try:
        for r, want in zip(reqs, ref["sha"]):
            reply = live09.raw(srv.port, r)
            if WSL and not reply and again < 5:     # WSL 1's select slept over bytes that were there
                again += 1
                reply = live09.raw(srv.port, r)
            was = chk.then(reply)
            worded += was != reply
            if was is None or live09.digest(was) != want:
                fails.append((r, reply))
    finally:
        srv.close()
    for r, reply in fails[:8]:
        print("    differs: %d bytes %r ... %r\n        here: %s"
              % (len(r), r[:90], r[-50:], live09.norm(reply)[:300].replace("\n", " | ")))
    if again: print("    asked again under WSL after an empty reply: %d" % again)
    print("L1  %d requests (%d errors about `mode` in new words): %d differ from 0.9 -> %s"
          % (len(reqs), worded, len(fails), "PASS" if not fails else "FAIL"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
