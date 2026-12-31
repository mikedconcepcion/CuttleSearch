"""A phrase of several tokens walked from its least frequent token gives what the walk
from its first token gives, and what a reference in Python finds in the rows' text.

  python -I host/phrase_check.py [--control place-index | place-minus]

Invented rows (600, four cells each) of words the stemmer leaves alone: a few common ones, some in a few rows,
some rare. The lines are phrases of two to four tokens cut from the rows themselves (so most match), the same
with one token changed, phrases made of a cell's last token and the next cell's first (they must not match
there), a token twice in a phrase, a prefix on the last token, and ORs of two phrases; all with k 1000.
  P1  with no marks the rows of each reply are the rows the reference finds; under `A +` and `A =` (a third
      of the rows marked) they are those of them that are marked
  P2  every reply is the reply of a host started with `--control phrase-first` (each phrase walked from its
      first token, as before), but for its steps and nanoseconds; under `A =` as a set
  P3  the phrases' least frequent token is first, in the middle and last often enough, and the steps in all
      are fewer than with `--control phrase-first`
A control builds query/find.tasm with one fault (needs Trine) and runs the host on it: the check must fail.
  place-index  a token's place is read as its index in the phrase as written
  place-minus  the place is subtracted
Uses build/cuttlesearch-host (CS_HOST names another). The last line says PASS or FAIL."""
import os
import random
import subprocess
import sys
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import list_check as lc                                          # noqa: E402

lc.HOST = os.environ.get("CS_HOST") or os.path.join(lc.TOP, "build", "cuttlesearch-host" + lc.EXE)
WORK = os.path.join(lc.TOP, "build", "check", "phrase")
COMMON = ["ca%02d" % i for i in range(12)]
MID = ["mi%02d" % i for i in range(40)]
RARE = ["ra%02d" % i for i in range(60)]
CONTROLS = {
    "place-index": ("        add  r2, r25, r2\n        xor  r3, r2, r25",
                    "        add  r2, r25, r26\n        xor  r3, r2, r25"),
    "place-minus": ("        add  r2, r25, r2\n        xor  r3, r2, r25",
                    "        sub  r2, r25, r2\n        xor  r3, r2, r25"),
}


def make_rows(n):
    rnd = random.Random(20261228)
    weights = [1.0 / (i + 1) for i in range(len(COMMON))]

    def word():
        x = rnd.random()
        return rnd.choices(COMMON, weights)[0] if x < 0.70 else rnd.choice(MID) if x < 0.92 else rnd.choice(RARE)
    rows = []
    for i in range(n):
        cells = [[word() for _ in range(k)] for k in (3, 2, rnd.randint(8, 50), 2)]
        if i % 9 == 0:                                   # a token twice in three: "x y x"
            x, y = rnd.choice(MID), rnd.choice(COMMON)
            at = rnd.randrange(len(cells[2]) - 2)
            cells[2][at:at + 3] = [x, y, x]
        rows.append((7 * i + 3, cells))
    return rows


def make_lines(rows, seed):
    """-> [(the line, [the phrases as (tokens, prefix on the last)])]"""
    rnd = random.Random(seed)

    def cut(n):
        while True:
            _, cells = rnd.choice(rows)
            c = rnd.choice(cells)
            if len(c) >= n:
                at = rnd.randrange(len(c) - n + 1)
                return list(c[at:at + n])
    out = []
    for i in range(420):
        kind = i % 7
        n = rnd.choice((2, 2, 3, 3, 4))
        ph = [(cut(n), False)]
        if kind == 1:                                    # one token changed
            ph[0][0][rnd.randrange(n)] = rnd.choice(MID + RARE)
        elif kind == 2:                                  # across a cell's end
            _, cells = rnd.choice(rows)
            c = rnd.randrange(3)
            ph = [([cells[c][-1], cells[c + 1][0]], False)]
        elif kind == 3:                                  # a token twice
            x, y = rnd.choice(MID), rnd.choice(COMMON)
            ph = [([x, y, x], False)]
        elif kind == 4:                                  # a prefix on the last token
            t = cut(n)
            t[-1] = t[-1][:3]
            ph = [(t, True)]
        elif kind == 5:                                  # two phrases
            ph.append((cut(rnd.choice((2, 3))), False))
        elif kind == 6:                                  # a rare token put first, in the middle or last
            t = cut(3)
            t[i // 7 % 3] = rnd.choice(RARE)
            ph = [(t, False)]
        line = "M 1000 " + " OR ".join('"%s"%s' % (" ".join(t), "*" if p else "") for t, p in ph)
        out.append((line, ph))
    return out


def holds(cells, tokens, prefix):
    n = len(tokens)
    for c in cells:
        for at in range(len(c) - n + 1):
            if c[at:at + n - 1] == tokens[:-1] and (c[at + n - 1].startswith(tokens[-1]) if prefix
                                                    else c[at + n - 1] == tokens[-1]):
                return True
    return False


def parse(reply):
    f = reply.split()
    if f[:1] != ["R"] or len(f) < 5: return None
    v = [int(x) for x in f[5:]]
    return int(f[3]), list(zip(v[0::2], v[1::2]))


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
    rows = make_rows(600)
    path = os.path.join(WORK, "rows.bin")
    with open(path, "wb") as f:
        f.write(lc.encode([(r, " ".join(c[0]), " ".join(c[1]), " ".join(c[2]), " ".join(c[3])) for r, c in rows]))
    asked = make_lines(rows, 3)
    lines = [x[0] for x in asked]
    marked = set(random.Random(8).sample([r for r, _ in rows], len(rows) // 3))
    m = " ".join(str(r) for r in sorted(marked))
    passes = [lines, ["A + " + m] + lines, ["A = " + m] + lines, ["A 0"]]
    new, _ = lc.ask(prog, path, passes)
    old, _ = lc.ask(["--control", "phrase-first"], path, passes)
    count = Counter(t for _, cells in rows for c in cells for t in c)

    def postings(tok, prefix):
        return sum(v for k, v in count.items() if k.startswith(tok)) if prefix else count.get(tok, 0)
    where = Counter()
    for _, ph in asked:
        for t, p in ph:
            n = [postings(x, p and j == len(t) - 1) for j, x in enumerate(t)]
            least = n.index(min(n))
            where["first" if least == 0 else "last" if least == len(t) - 1 else "middle"] += 1
    bad = [0, 0]
    rows_seen = steps_new = steps_old = 0
    for i, (line, ph) in enumerate(asked):
        want = set(r for r, cells in rows if any(holds(cells, t, p) for t, p in ph))
        for j, (got, ref) in enumerate(((new[0][i], old[0][i]), (new[1][i + 1], old[1][i + 1]),
                                        (new[2][i + 1], old[2][i + 1]))):
            g, o = parse(got), parse(ref)
            if g is None or o is None:
                bad[0] += 1; bad[1] += 1; continue
            expect = want if j == 0 else want & marked
            bad[0] += set(x[0] for x in g[1]) != expect or len(g[1]) != len(expect)
            bad[1] += (sorted(g[1]) != sorted(o[1])) if j == 2 else (lc.strip(got) != lc.strip(ref))
            rows_seen += len(g[1])
            if j == 0: steps_new += g[0]; steps_old += o[0]
    n = 3 * len(asked)
    print("P1  %d replies (%d rows): %d do not hold the rows the reference finds -> %s"
          % (n, rows_seen, bad[0], "PASS" if not bad[0] else "FAIL"))
    print("P2  %d replies: %d differ from the walk from the first token -> %s"
          % (n, bad[1], "PASS" if not bad[1] else "FAIL"))
    often = min(where["first"], where["middle"], where["last"]) >= 40
    fewer = steps_new < steps_old
    print("P3  the least frequent token is first in %d phrases, in the middle in %d, last in %d; steps %d against %d "
          "from the first token (%.2f) -> %s" % (where["first"], where["middle"], where["last"], steps_new, steps_old,
                                               steps_new / max(steps_old, 1), "PASS" if often and fewer else "FAIL"))
    ok = not any(bad) and often and fewer and rows_seen > 1000
    if control:
        print("control %s: %s" % (control, "caught" if any(bad) else "NOT caught"))
    print("%s: phrase_check" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__": sys.exit(main())
