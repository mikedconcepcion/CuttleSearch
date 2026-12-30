"""The best rows leave the find program's heap in order, whatever k is, and as before.

  python -I host/heap_check.py [--control tie-left | no-right | stop-early]      (needs Trine)

Invented rows (600) in which many rows have exactly the same text, so that their scores are equal and the
order among them is by row. Lines of one word and of two or three words joined by OR (the host's match
line has no other form for several words; phrases are phrase_check's), each with k of 1, 2, 3, 7, 10, 50,
300 and 1000; asked with `--lists 0` (the walk), with lists (three passes, the third is read: windows and heads
answer) and under `A +` with a third of the rows marked.
  H1  every reply is in order: scores falling, equal scores by rising row
  H2  the rows of a reply with k 1000 are the rows a reference in Python finds in the rows' text (under `A +`:
      those of them that are marked), and equal scores are there (the check would say nothing without them)
  H3  a reply with a smaller k is the start of the reply with k 1000
  H4  every reply is, but for steps and nanoseconds, the reply of the same host on the find program with the
      routine `sdown` as it was before (its text is below; built here), and the steps in all are fewer
A control builds query/find.tasm with one fault and runs the host on it: the check must fail.
  tie-left    equal children: the left is taken without reading the rows
  no-right    the right child is never read
  stop-early  the sinking row stops at a child with an equal score, whatever the rows
Uses build/cuttlesearch-host (CS_HOST names another). The last line says PASS or FAIL."""
import os
import random
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import list_check as lc                                          # noqa: E402

lc.HOST = os.environ.get("CS_HOST") or os.path.join(lc.TOP, "build", "cuttlesearch-host" + lc.EXE)
WORK = os.path.join(lc.TOP, "build", "check", "heap")
KS = (1, 2, 3, 7, 10, 50, 300, 1000)
OLD_SDOWN = """sdown:
        shl  r11, r8, r39
        addi r11, r11, 1
        mov  r10, r8
        ge   r12, r11, r9
        jnz  r12, sd_r
        mov  r1, r11
        mov  r2, r10
        call worse
        jz   r0, sd_r
        mov  r10, r11
sd_r:
        addi r11, r11, 1
        ge   r12, r11, r9
        jnz  r12, sd_cmp
        mov  r1, r11
        mov  r2, r10
        call worse
        jz   r0, sd_cmp
        mov  r10, r11
sd_cmp:
        eq   r12, r10, r8
        jnz  r12, sd_done
        mov  r1, r8
        mov  r2, r10
        call hswap
        mov  r8, r10
        jmp  sdown
sd_done:
        ret
"""
TIE = ("        ldx.64 r0, r50, r4              ; equal scores: the greater row is the worse (as `worse`)\n"
       "        ldx.64 r3, r50, r10\n        gt   r0, r0, r3\n        jnz  r0, sd_cmp\n")
CONTROLS = {
    "tie-left": (TIE, "        jmp  sd_cmp\n"),
    "no-right": ("        ge   r0, r12, r9\n        jnz  r0, sd_cmp\n",
                 "        li   r0, 1\n        jnz  r0, sd_cmp\n"),
    "stop-early": ("        ldx.64 r0, r50, r4\n        gt   r0, r0, r1\n        jz   r0, sd_put\n",
                   "        jmp  sd_put\n"),
}


def assemble(text, name):
    tool = lc.trine()
    tasm, tbin = os.path.join(WORK, name + ".tasm"), os.path.join(WORK, name + ".tbin")
    with open(tasm, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return tbin if tool and not subprocess.run([tool, "asm", tasm, "-o", tbin]).returncode else None


def make_rows(n):
    """A few texts, each in many rows: rows of one text score the same for every query."""
    rnd = random.Random(20261229)
    common, mid = ["ha%02d" % i for i in range(6)], ["hm%02d" % i for i in range(20)]
    texts = []
    for _ in range(36):
        body = [rnd.choice(common) if rnd.random() < 0.7 else rnd.choice(mid) for _ in range(rnd.randint(6, 30))]
        texts.append(([rnd.choice(common), rnd.choice(mid)], [rnd.choice(mid)], body, [rnd.choice(common)]))
    rows = [(5 * i + 2, texts[rnd.randrange(len(texts))] if i % 10 else
             ([rnd.choice(mid)], [rnd.choice(common)], [rnd.choice(mid) for _ in range(rnd.randint(3, 40))], ["ha00"]))
            for i in range(n)]
    return rows, common, mid


def make_lines(common, mid):
    rnd = random.Random(4)
    asked = [("one", [w]) for w in common[:4] + mid[:4]]
    asked += [("any", rnd.sample(common, 2)) for _ in range(3)] + [("any", [rnd.choice(common), rnd.choice(mid)])
                                                                   for _ in range(3)]
    asked += [("any", rnd.sample(common + mid, 2)) for _ in range(4)] + [("any", rnd.sample(mid, 3)) for _ in range(2)]
    out = []
    for kind, words in asked:
        for k in KS:
            out.append(("M %d %s" % (k, " OR ".join('"%s"' % w for w in words)), kind, words, k))
    return out


def parse(reply):
    f = reply.split()
    if f[:1] != ["R"] or len(f) < 5: return None
    v = [int(x) for x in f[5:]]
    return int(f[3]), list(zip(v[0::2], v[1::2]))


def main():
    a = sys.argv[1:]
    control = a[a.index("--control") + 1] if "--control" in a else None
    os.makedirs(WORK, exist_ok=True)
    src = open(os.path.join(lc.TOP, "query", "find.tasm"), encoding="utf-8").read()
    at = src.find("\nsdown:")
    end = src.find("\n; ----", at)
    if at < 0 or end < 0:
        print("find.tasm has no routine sdown: FAIL")
        return 1
    before = assemble(src[:at + 1] + OLD_SDOWN + src[end + 1:], "find_swap")
    prog = []
    if control:
        old, new = CONTROLS[control]
        tbin = assemble(src.replace(old, new), "find_ctl") if src.count(old) == 1 else None
        if not tbin:
            print("control %s: its lines are not in find.tasm once, or no Trine was found: FAIL" % control)
            return 1
        prog = ["--prog", "find=" + tbin]
    if not before:
        print("the program with the old sdown did not assemble (TRINE, TRINE_KIT or TRINE_SRC?): FAIL")
        return 1
    rows, common, mid = make_rows(600)
    path = os.path.join(WORK, "rows.bin")
    with open(path, "wb") as f:
        f.write(lc.encode([(r, " ".join(c[0]), " ".join(c[1]), " ".join(c[2]), " ".join(c[3])) for r, c in rows]))
    asked = make_lines(common, mid)
    lines = [x[0] for x in asked]
    marked = set(random.Random(9).sample([r for r, _ in rows], len(rows) // 3))
    m = "A + " + " ".join(str(r) for r in sorted(marked))
    forms = (("the walk", ["--lists", "0"], [lines], 0, 0, None), ("lists", [], [lines] * 3, 2, 0, None),
             ("marked", ["--lists", "0"], [[m] + lines], 0, 1, marked))
    bad = [0, 0, 0, 0]
    n = ties = rows_seen = steps_new = steps_old = 0
    for name, extra, passes, which, skip, only in forms:
        new, _ = lc.ask(extra + prog, path, passes)
        old, _ = lc.ask(extra + ["--prog", "find=" + before], path, passes)
        got = [parse(x) for x in new[which][skip:]]
        full = {}
        for (line, kind, words, k), g, raw, ref in zip(asked, got, new[which][skip:], old[which][skip:]):
            n += 1
            if g is None:
                bad[0] += 1; bad[1] += 1; bad[2] += 1; bad[3] += 1
                continue
            pairs = g[1]
            rows_seen += len(pairs)
            bad[0] += any(p[1] < q[1] or (p[1] == q[1] and p[0] > q[0]) for p, q in zip(pairs, pairs[1:]))
            ties += sum(1 for p, q in zip(pairs, pairs[1:]) if p[1] == q[1])
            key = (kind, tuple(words))
            if k == 1000:
                full[key] = pairs
                want = set(r for r, c in rows if any(any(w in cell for cell in c) for w in words)
                           and (only is None or r in only))
                bad[1] += set(p[0] for p in pairs) != want or len(pairs) != len(want)
            bad[3] += lc.strip(raw) != lc.strip(ref)
            steps_new += g[0]
            steps_old += (parse(ref) or (0, 0))[0]
        for (line, kind, words, k), g in zip(asked, got):
            bad[2] += g is None or g[1] != full.get((kind, tuple(words)), [])[:k]
    fewer = steps_new < steps_old
    print("H1  %d replies (%d rows, %d neighbours with equal scores): %d out of order -> %s"
          % (n, rows_seen, ties, bad[0], "PASS" if not bad[0] and ties > 1000 else "FAIL"))
    print("H2  with k 1000: %d replies do not hold the rows the reference finds -> %s"
          % (bad[1], "PASS" if not bad[1] else "FAIL"))
    print("H3  %d replies are not the start of the reply with k 1000 -> %s"
          % (bad[2], "PASS" if not bad[2] else "FAIL"))
    print("H4  %d replies differ from the program with the old sdown; steps %d against %d (%.2f) -> %s"
          % (bad[3], steps_new, steps_old, steps_new / max(steps_old, 1), "PASS" if not bad[3] and fewer else "FAIL"))
    ok = not any(bad) and fewer and ties > 1000
    if control:
        print("control %s: %s" % (control, "caught" if any(bad) else "NOT caught"))
    print("%s: heap_check" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__": sys.exit(main())
