"""A query under mode 3 (`A = ids`, "covering") gives the rows of mode 1 in no order, and
modes 1 and 2 give what the query with no marks gives, cut to the marked rows or to the others.

  python -I host/cover_check.py [--control lst-eq | ctb-eq | cover-first]

On list_check's invented rows (400: fewer than the 1,000 a reply holds, so a reply with no marks is every row the
query matches), with `--lists 0` (the walk) and with lists (three passes first, so that lists are made), for
marked sets of no row, one row, a third of the rows and every row, and lines of one word, several words,
phrases, prefixes and ORs, all with k 1000:
  C1  under `A +` the reply is the no-marks reply cut to the marked rows, in its order, with its scores
  C2  under `A -` it is the no-marks reply cut to the other rows
  C3  under `A =` the rows are those of `A +` as a set, each once, every score zero, and the count the same
The reference is the host's own reply with no marks: a row's score does not depend on the marks.
A control builds query/find.tasm with one fault (needs Trine) and runs the host on it: the check must fail.
  lst-eq       the list's test passes over the marked rows, not the others
  ctb-eq       the walk's test does
  cover-first  the covering output starts at its second entry
Uses build/cuttlesearch-host (CS_HOST names another). The last line says PASS or FAIL."""
import os
import random
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import list_check as lc                                          # noqa: E402

lc.HOST = os.environ.get("CS_HOST") or os.path.join(lc.TOP, "build", "cuttlesearch-host" + lc.EXE)
WORK = os.path.join(lc.TOP, "build", "check", "cover")
CONTROLS = {
    "lst-eq": ("        ne   r16, r18, r26\n        jnz  r16, lst_nx",
               "        eq   r16, r18, r26\n        jnz  r16, lst_nx"),
    "ctb-eq": ("        ne   r16, r18, r26\n        jnz  r16, ctb_nx",
               "        eq   r16, r18, r26\n        jnz  r16, ctb_nx"),
    "cover-first": ("cover:\n        li   r22, 0\n", "cover:\n        li   r22, 1\n"),
}


def lines(seed):
    rnd = random.Random(seed)
    out = []
    for i in range(90):
        w = [rnd.choice(lc.WORDS) for _ in range(3)]
        m = rnd.sample(lc.MID, 3)
        out.append((
            "Q 1000 %s" % w[0],
            "Q 1000 %s %s %s" % (w[0], w[1], w[2]),
            'M 1000 "%s"' % w[0],
            'M 1000 "%s %s" OR "%s"' % (w[0], w[1], w[2]),
            'M 1000 "%s"* OR "%s"' % (w[0][:3], w[1]),
            'M 1000 "%s" OR "%s" OR "%s"' % (w[0], rnd.choice(lc.RARE), w[1]),
            "Q 1000 %s %s" % (rnd.choice(lc.RARE), w[0]),
            'M 1000 "%s"' % m[0],
            'M 1000 %s' % " OR ".join('"%s"' % x for x in m),
        )[i % 9])
    return out


def parse(reply):
    """-> (rows written, rows found, [(row, score)]) or None for a reply that is not an R line."""
    f = reply.split()
    if f[:1] != ["R"] or len(f) < 5: return None
    v = [int(x) for x in f[5:]]
    return int(f[1]), int(f[2]), list(zip(v[0::2], v[1::2]))


def main():
    a = sys.argv[1:]
    control = a[a.index("--control") + 1] if "--control" in a else None
    os.makedirs(WORK, exist_ok=True)
    prog = []
    if control:
        src = open(os.path.join(lc.TOP, "query", "find.tasm"), encoding="utf-8").read()
        old, new = CONTROLS[control]
        tool = lc.trine()
        tasm, tbin = os.path.join(WORK, "find_ctl.tasm"), os.path.join(WORK, "find_ctl.tbin")
        with open(tasm, "w", encoding="utf-8", newline="\n") as f:
            f.write(src.replace(old, new))
        if src.count(old) != 1 or not tool or subprocess.run([tool, "asm", tasm, "-o", tbin]).returncode:
            print("control %s: its line is not in find.tasm once, no Trine was found, or it did not assemble: FAIL"
                  % control)
            return 1
        prog = ["--prog", "find=" + tbin]
    rows = os.path.join(WORK, "rows.bin")
    ids = lc.invented(rows, 400)
    asked = lines(11)
    rnd = random.Random(5)
    sets = [("no row", []), ("one row", [ids[37]]), ("a third", rnd.sample(ids, len(ids) // 3)), ("every row", ids)]
    bad = [0, 0, 0]
    seen = [0, 0, 0, 0]                     # replies compared; rows under A +; under A -; under A =
    for name, extra in (("the walk", ["--lists", "0"]), ("lists", [])):
        passes = [asked, asked, asked]                              # lists are made at a word's later uses
        for _, s in sets:
            m = " ".join(str(r) for r in s)
            passes += [["A + " + m] + asked, ["A - " + m] + asked, ["A = " + m] + asked]
        got, _ = lc.ask(extra + prog, rows, passes + [["A 0"]])
        free = [parse(x) for x in got[2]]
        if any(x is None for x in free):
            print("%s: a line with no marks was refused: %s" % (name, [g for g in got[2] if parse(g) is None][:1]))
            return 1
        for si, (sname, s) in enumerate(sets):
            inset = set(s)
            plus, minus, cover = (got[3 + 3 * si + j][1:] for j in range(3))
            for i in range(len(asked)):
                p, n, c = parse(plus[i]), parse(minus[i]), parse(cover[i])
                if p is None or n is None or c is None:
                    bad[0] += 1; continue
                want_p = [x for x in free[i][2] if x[0] in inset]
                want_n = [x for x in free[i][2] if x[0] not in inset]
                bad[0] += p[2] != want_p or p[0] != len(want_p) or p[1] != len(want_p)
                bad[1] += n[2] != want_n or n[0] != len(want_n) or n[1] != len(want_n)
                crow = [x[0] for x in c[2]]
                bad[2] += (sorted(crow) != sorted(x[0] for x in want_p) or any(x[1] for x in c[2])
                           or c[0] != len(want_p) or c[1] != len(want_p))
                seen[0] += 1; seen[1] += len(want_p); seen[2] += len(want_n); seen[3] += len(crow)
    print("C1  %d replies under A + (%d rows): %d differ from the no-marks reply cut to the marked rows -> %s"
          % (seen[0], seen[1], bad[0], "PASS" if not bad[0] else "FAIL"))
    print("C2  %d replies under A - (%d rows): %d differ from the no-marks reply cut to the other rows -> %s"
          % (seen[0], seen[2], bad[1], "PASS" if not bad[1] else "FAIL"))
    print("C3  %d replies under A = (%d rows): %d are not the rows of A + once each with scores of zero -> %s"
          % (seen[0], seen[3], bad[2], "PASS" if not bad[2] else "FAIL"))
    ok = not any(bad) and seen[1] > 1000 and seen[3] == seen[1]
    if control:
        print("control %s: %s" % (control, "caught" if any(bad) else "NOT caught"))
    print("%s: cover_check" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__": sys.exit(main())
