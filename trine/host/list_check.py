"""A term's list gives the answers the walk gives.

  python -I host/list_check.py [--control list-short] [--corpus DOCS Q...]

  G1  on invented rows, three passes of the same lines to the host with `--lists 0` and with lists: every reply
      the same but its steps and its nanoseconds (rows, Q44 scores, matched counts); the lines are words alone
      and together, phrases, prefixes, mixes of these, k 1, 10 and 1,000, with no marks, with a marked set
      kept and with it left out; and the host says it used lists, and heads.
  G3  with `--lists 1` and words whose lists pass a megabyte together: some lists are refused, the store's
      words never pass the bound, the answers are the same.
  G6  --corpus DOCS Q...: the same comparison on a text of a document a line and files of a query a line
      (three passes); nothing of them is printed but counts.

--control list-short (a list is recorded one row short), head-skip (a head is read one entry late) or
bulk-short (lists an entry short in a query answered by windows) or dense-shift (a dense form read
one window late) starts the host with that control: G1 must fail. --control track-keep builds find.tasm
without the listed rows' clearing (needs Trine) and runs the host on it: G1 must fail; --control mk-first
 the same without the line that adds a row's later postings to its W.
--control count-form the same without the line that adds a counted window's rows to the rows matched.
--control shead-flat the same without shead's compare (a short list's head in the list's order): G1
must fail; --control shead-off starts the host with no head made from a short list: G1 must pass, none made.
Uses build/cuttlesearch-host-nodb (CS_HOST names another). The last line says PASS or FAIL.
"""
import os
import random
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
EXE = ".exe" if os.name == "nt" else ""
HOST = os.environ.get("CS_HOST") or os.path.join(TOP, "build", "cuttlesearch-host-nodb" + EXE)
WORK = os.path.join(TOP, "build", "check", "list")
WORDS = ("amber basalt cedar delta ember fjord garnet harbor inlet juniper kelp lagoon marsh nectar "
         "onyx pumice quartz reef shale tundra umber vale willow xenon yarrow zephyr").split()
RARE = ["rare%02d" % i for i in range(40)]
MID = ["mid%02d" % i for i in range(30)]     # Each in about 3% of the rows: listed, never dense


def trine():
    """Trine's program: TRINE names it, else it is in the kit of TRINE_KIT or the checkout of TRINE_SRC; "" if not."""
    exe = "trine" + EXE
    kit, src = os.environ.get("TRINE_KIT"), os.environ.get("TRINE_SRC") or os.path.join(TOP, "..", "..", "Trine")
    path = os.environ.get("TRINE") or os.path.join(*((kit, "bin", exe) if kit else (src, "build", exe)))
    return path if os.path.exists(path) else ""


def encode(rows):
    out = []
    for r in rows:
        out.append(struct.pack("<q", r[0]))
        for t in r[1:5]:
            t = t.encode()
            out.append(struct.pack("<I", len(t)) + t)
    return b"".join(out)


def invented(path, n, big=False):
    """n rows of invented words: common ones (WORDS), words in a few rows (RARE); big: a wide vocabulary too."""
    rnd = random.Random(20261227 + n)
    mid = random.Random(77 + n)         # its own stream: the rows of the earlier steps keep their words
    wide = ["w%04d" % i for i in range(3000)] if big else []
    rows = []
    for i in range(n):
        def text(k):
            return " ".join(rnd.choice(WORDS) for _ in range(k))
        body = text(rnd.randint(5, 60))
        if rnd.random() < 0.1:
            body += " " + rnd.choice(RARE)
        if big:
            body += " " + " ".join(rnd.choice(wide) for _ in range(40))
        if mid.random() < 0.6:
            body += " " + " ".join(mid.sample(MID, mid.randint(1, 2)))
        rows.append((7 * i + 3, text(3), text(2), body, text(2)))
    with open(path, "wb") as f:
        f.write(encode(rows))
    return [r[0] for r in rows]


def lines_for(rowids, seed):
    rnd = random.Random(seed)
    out = []
    for _ in range(140):
        k = rnd.choice((1, 10, 10, 1000))
        kind = rnd.randrange(8)
        w = [rnd.choice(WORDS) for _ in range(3)]
        if kind == 0:
            out.append("Q %d %s" % (k, w[0]))
        elif kind == 1:
            out.append("Q %d %s %s %s" % (k, w[0], w[1], w[2]))
        elif kind == 2:
            out.append("Q %d %s %s" % (k, rnd.choice(RARE), w[0]))
        elif kind == 3:
            out.append('M %d "%s"' % (k, w[0]))
        elif kind == 4:
            out.append('M %d "%s %s" OR "%s"' % (k, w[0], w[1], w[2]))
        elif kind == 5:
            out.append('M %d "%s"* OR "%s"' % (k, w[0][:3], w[1]))
        elif kind == 6:
            out.append('M %d "%s" OR "%s" OR "%s"' % (k, w[0], rnd.choice(RARE), w[0]))
        else:
            out.append("Q %d %s nosuchword %s" % (k, w[0], w[0]))
    more = random.Random(seed + 1000)   # Several words with no very common one, a few rows a window
    for i in range(50):
        k = more.choice((1, 10, 10, 1000))
        n = (3, 3, 4, 3, 9)[i % 5]      # nine of them: more rows than a window lists
        w = more.sample(MID, n)
        out.append('M %d %s' % (k, " OR ".join('"%s"' % x for x in w)) if i % 5 == 3 else "Q %d %s" % (k, " ".join(w)))
    some = rnd.sample(rowids, len(rowids) // 3)
    marked = " ".join(str(r) for r in some)
    alone = random.Random(seed + 2000)  # Each rare word alone (a short list): half of them before
    short = ["Q %d %s" % (alone.choice((1, 10, 1000)), w) for w in RARE]   # any other line names them
    return (short[:20] + out + short[20:] + ["A + " + marked] + out[:60] + ["A - " + marked] + out[60:120]
            + ["A 0"] + out[:20])


def ask(extra, rows, passes):
    """The host on the rows file; `passes` a list of lists of lines. -> (replies a pass, the I line's numbers)."""
    p = subprocess.Popen([HOST, rows, "--k", "2"] + extra, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE)
    if p.stdout.readline().split()[:1] != [b"ready"]:
        p.kill()
        raise RuntimeError("the host did not start: " + p.stderr.read().decode(errors="replace")[:200])
    got = []
    for asked in passes:
        one = []
        for ln in asked:            # a line, then its reply: both pipes are small
            p.stdin.write(ln.encode() + b"\n")
            p.stdin.flush()
            one.append(p.stdout.readline().decode("utf-8", "replace").rstrip("\r\n"))
        got.append(one)
    p.stdin.write(b"I\n")
    p.stdin.flush()
    info = p.stdout.readline().split()
    p.stdin.close()
    p.wait(timeout=120)
    return got, [int(x) for x in info[2:10]] if info[:2] == [b"I", b"lists"] else None


def strip(reply):
    f = reply.split()
    return f[:3] + f[5:] if f[:1] == ["R"] else f


def compare(off, on):
    differ = total = 0
    for a, b in zip(off, on):
        for x, y in zip(a, b):
            total += 1
            differ += strip(x) != strip(y)
    return total, differ


def main():
    a = sys.argv[1:]
    control = a[a.index("--control") + 1] if "--control" in a else None
    corpus = a[a.index("--corpus") + 1:] if "--corpus" in a else None
    os.makedirs(WORK, exist_ok=True)
    extra = ["--control", control] if control else []
    if control in ("track-keep", "mk-first", "count-form", "shead-flat"):   # find.tasm less that mark's lines
        src = [ln for ln in open(os.path.join(HERE, "..", "query", "find.tasm"), encoding="utf-8")
               if "; " + control not in ln]
        tool = trine()
        tasm, tbin = os.path.join(WORK, "find_track_keep.tasm"), os.path.join(WORK, "find_track_keep.tbin")
        with open(tasm, "w", encoding="utf-8", newline="\n") as f:
            f.writelines(src)
        if not tool or subprocess.run([tool, "asm", tasm, "-o", tbin]).returncode:
            print("control %s: no Trine was found, or the program did not assemble: FAIL" % control)
            return 1
        extra = ["--prog", "find=" + tbin]
    failed = 0
    if corpus:
        rows = os.path.join(WORK, "corpus.rows")
        docs = [ln.rstrip(b"\r") for ln in open(corpus[0], "rb").read().split(b"\n") if ln.strip()]
        with open(rows, "wb") as f:
            for i, body in enumerate(docs):
                f.write(struct.pack("<q", i + 1) + struct.pack("<I", 0) * 2 + struct.pack("<I", len(body)) + body
                        + struct.pack("<I", 0))
        asked = []
        for qf in corpus[1:]:
            asked += ["Q 10 " + ln.strip() for ln in open(qf, encoding="utf-8").read().split("\n") if ln.strip()]
        off, _ = ask(["--lists", "0"], rows, [asked] * 3)
        on, info = ask(extra, rows, [asked] * 3)
        total, differ = compare(off, on)
        ok = not differ and info and info[0] > 0 and info[2] > 0 and info[3] > 0
        failed += not ok
        print("G6  the corpus: %d documents, %d replies, %d differ; lists made %d, words %d, uses %d, heads %d,"
              " windows %d -> %s" % (len(docs), total, differ, info[0], info[1], info[2], info[3], info[4],
                                    "PASS" if ok else "FAIL"))
    else:
        rows = os.path.join(WORK, "invented.rows")
        ids = invented(rows, 9000)     # Three windows, so what a window leaves is seen by the next
        passes = [lines_for(ids, 5)] * 3
        off, none = ask(["--lists", "0"], rows, passes)
        on, info = ask(extra, rows, passes)
        total, differ = compare(off, on)
        answered = sum(x.startswith("R ") for p in on for x in p)
        hits = sum(int(x.split()[1]) for p in on for x in p if x.startswith("R "))
        ok = (not differ and info and info[0] >= 20 and info[2] > 500 and info[3] > 30 and info[4] >= 50
              and info[5] >= 5 and info[6] > 50 and info[4] - info[6] >= 50 and none == [0] * 8 and hits > 20000
              and (info[7] == 0 if control == "shead-off" else info[7] >= 20))
        print("G1  invented rows: %d replies (%d answered, %d rows returned), %d differ; lists made %d, words %d,"
              " uses %d, heads %d, windows %d, dense %d, started from one %d; with --lists 0: %s -> %s"
              % (total, answered, hits, differ, info[0], info[1], info[2], info[3], info[4], info[5], info[6], none,
                 "PASS" if ok else "FAIL"))
        print("    heads made from short lists: %d" % info[7])
        if control == "shead-off":
            print("control shead-off: G1 %s" % ("passed with no short head, as it must: PASS" if ok else "FAIL"))
            return 0 if ok else 1
        if control:
            print("control %s: G1 %s" % (control, "failed, as it must: PASS" if not ok else "passed: FAIL"))
            return 0 if not ok else 1
        failed += not ok
        big = os.path.join(WORK, "wide.rows")
        ids = invented(big, 12000, big=True)
        rnd = random.Random(11)
        wide = ["Q 10 w%04d %s" % (rnd.randrange(3000), rnd.choice(WORDS)) for _ in range(1500)]
        passes = [wide] * 3
        off, _ = ask(["--lists", "0"], big, passes)
        on, info = ask(["--lists", "1"], big, passes)
        full, info_full = ask([], big, passes)
        total, differ = compare(off, on)
        bound = 1048576 // 8
        ok = (not differ and info and 0 < info[1] <= bound and info_full[0] > info[0] and info_full[1] > bound
              and not compare(off, full)[1])
        failed += not ok
        print("G3  a store of 1 MB: %d replies, %d differ; lists made %d of the %d a full store makes, words %d"
              " (the bound %d; a full store uses %d) -> %s" % (total, differ, info[0], info_full[0], info[1], bound,
                                                             info_full[1], "PASS" if ok else "FAIL"))
    print("%s: list_check" % ("PASS" if not failed else "FAIL"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
