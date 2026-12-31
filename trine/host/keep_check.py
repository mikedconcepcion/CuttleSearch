"""An index kept beside a database (docs/KEPT.md): the lines N, W, G, P and S, and a start from a saved index.

  python -I -X utf8 host/keep_check.py [HOST] [--places 2000]

  K1  invented rows are added, deleted and replaced in ten rounds: the index made again by N answers as one built from
      a rows file written here
  K2  the index W saves, opened by a new process, answers the same, and so does one of --write-index
  K3  G gives each row by its number, after N and from the saved index; a missing and a moved row are told apart
  K4  snippets, against SQLite's FTS5
  K5  what cannot be done is refused with a reason, and the index of before goes on answering
  K6  a saved index with a changed byte (all of the header, --places of the rest), cut short or made longer is refused
      at the start; with its checksum put right again it may start, and must not crash
  K7  every example of docs/KEPT.md gives the replies the page shows
  K8  controls: a row left out, a row changed after N, an index saved before a change, and snippets by a program with
      a planted fault (--control tri3) must each be seen

HOST defaults to build/cuttlesearch-host. The last line says PASS or FAIL."""
import os
import random
import re
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ARGS = [a for a in sys.argv[1:] if not a.startswith("--") and not a.isdigit()]
PLACES = int(sys.argv[sys.argv.index("--places") + 1]) if "--places" in sys.argv else 2000
HOST = os.path.abspath(ARGS[0] if ARGS else os.path.join(HERE, "..", "build", "cuttlesearch-host"))
HOST += ".exe" if os.name == "nt" and not HOST.endswith(".exe") else ""
PAGE = os.path.join(HERE, "..", "..", "docs", "KEPT.md")
WORDS = ("kiln glaze cone firing Zürich naïve 東京 émigré ash clay wheel config_loader back\\slash one,two "
         "semi;colon re-fire key days O'Hara restarts restarting 12.5 tab\there. Then: stop! Why? ending.").split(" ")
ASKED = ['"kiln"', '"glaze" OR "cone"', '"fir"*', '"one two"', '"zurich"', '"東京"', '"config_loader"', '"restart"',
         '"key"', '"day"', '"n"', '"back slash"', '("ash" OR "clay") OR "wheel"', '"nowhere"', '"far end"', '"middle"']
NOTES = "notes id:0,ref:0,kind:2,file:2,line:0,checked:2,status:2,flags:2,title:2,part:2,body:2,tags:2"
PIECE = 15_000
bad = []


def check(name, ok, more=""):
    print("%s %s%s" % ("ok  " if ok else "FAIL", name, ": " + more if more else ""), flush=True)
    bad.extend([] if ok else [name])


class Host:
    def __init__(self, folder, rows, *more):
        self.p = subprocess.Popen([HOST, rows, *more], cwd=folder, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE)
        self.ready = self.p.stdout.readline()

    def line(self, text):
        self.p.stdin.write(text.encode() + b"\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().decode().rstrip("\r\n")

    def ok(self, text):
        r = self.line("D " + text)
        if not r.startswith("D +OK"):
            raise SystemExit("keep_check: %s: %s" % (text[:60], r[:120]))

    def answers(self):
        """Without a reply's third and fourth number: the steps and the time."""
        out = [self.line("M 1000 " + q).split() for q in ASKED]
        return [" ".join(r[:3] + r[5:]) for r in out]

    def close(self):
        """What the process ended with, and what it said on its error output."""
        said = self.p.communicate(timeout=30)[1]
        return self.p.returncode, said


def esc(v):
    return v.replace("\\", "\\\\").replace(",", "\\,").replace("\n", "\\n").replace("\r", "\\r")


def text(rnd, n):
    return "".join(rnd.choice(WORDS) + rnd.choice((" ", " ", "\n", ", ")) for _ in range(n))


def cells(rid, row):
    return [str(rid), str(rid), row[4], "f%d" % (rid >> 20), str(rid % 97), "", row[5], ""] + row[:4]


def put(h, rnd, rid, row):
    parts = [row[2][i:i + PIECE] for i in range(0, max(len(row[2]), 1), PIECE)]
    h.ok("INSERT 0 0 " + ",".join(map(esc, cells(rid, row[:2] + [parts[0]] + row[3:]))))
    later = list(enumerate(parts[1:], 1))
    rnd.shuffle(later)
    for n, part in later:
        h.ok("INSERT 0 6 %d,%d,%s" % (rid, n, esc(part)))


def drop(h, rid):
    h.ok("SQL 0 DELETE FROM notes WHERE id = %d" % rid)
    h.ok("SQL 0 DELETE FROM more WHERE id = %d" % rid)


def tables(h):
    h.ok("OPEN")
    for t in [NOTES] + ["t%d a:0" % i for i in range(1, 6)] + ["more id:0,part:0,body:2"]:
        h.ok("CREATE 0 " + t)


def rows_file(path, rows):
    with open(path, "wb") as f:
        for rid in sorted(rows):
            f.write(struct.pack("<q", rid))
            for t in rows[rid][:4]:
                f.write(struct.pack("<I", len(t.encode())) + t.encode())


def unesc(line):
    """The cells of a row as a GET gives them."""
    out, i = [""], 0
    while i < len(line):
        if line[i] == "\\":
            i += 1
            out[-1] += {"n": "\n", "r": "\r"}.get(line[i], line[i])
        elif line[i] == ",":
            out.append("")
        else:
            out[-1] += line[i]
        i += 1
    return out


def wrong_rows(h, rows, ids):
    """How many of G's lines are not what the row holds (of a long body, its first piece)."""
    h.p.stdin.write(("G 0 " + " ".join(map(str, ids)) + "\n").encode())
    h.p.stdin.flush()
    wrong = 0
    for rid in ids:
        r = h.p.stdout.readline().decode().rstrip("\r\n")
        if rid not in rows:
            wrong += r != "G -"
            continue
        row = rows[rid]
        wrong += unesc(r.split(" ", 2)[-1]) != cells(rid, row[:2] + [row[2][:PIECE]] + row[3:])
    return wrong


def rounds(d):
    """K1 to K3, K5 and two of the controls, on one database that changes."""
    rnd, rows, used = random.Random(41), {}, 0
    open(os.path.join(d, "none"), "wb").close()
    h = Host(d, "none", "--db")
    early = h.line("W 0 x.csidx\tx.snap")
    tables(h)
    same = saved = built = wrong = asked = hits = 0
    for n in range(10):
        for _ in range(rnd.choice((5, 60, 200)) if n else 0):
            if rows and rnd.random() < 0.4:
                rid = rnd.choice(sorted(rows))
                drop(h, rid)
                del rows[rid]
                continue
            used += 1
            rid = (rnd.randrange(1, 30) << 20) + used
            body = text(rnd, rnd.randrange(40))
            if rnd.random() < 0.02:
                body = "lorem, " * 9000 + "middle " + "ipsum\\ " * 9000 + "far end"
            rows[rid] = [text(rnd, 2), text(rnd, rnd.randrange(3)), body, rnd.choice(("", "ash", "glaze cone")),
                         rnd.choice(("note", "code", "plan")), rnd.choice(("", "old"))]
            put(h, rnd, rid, rows[rid])
        got = h.line("N 0")
        rows_file(os.path.join(d, "rows"), rows)
        u = Host(d, "rows", "--write-index", "built.csidx")
        want = u.answers()
        u.close()
        same += got == "N %d" % len(rows) and h.answers() == want
        hits += sum(int(r.split()[2]) for r in want)
        h.ok("SAVE 0 %d.snap" % n)
        f = Host(d, "idx:%d.csidx" % n if h.line("W 0 %d.csidx\t%d.snap" % (n, n)).startswith("W ") else "none", "--db")
        f.ok("LOAD %d.snap" % n)
        saved += f.answers() == want
        ids = sorted(rows) + [5 << 40]
        wrong += wrong_rows(f, rows, ids) + wrong_rows(h, rows, ids)
        asked += 2 * len(ids)
        f.close()
        f = Host(d, "idx:built.csidx", "--db")
        f.ok("LOAD %d.snap" % n)
        built += f.answers() == want and f.line("G 0 1") == "E the rows are not known"
        f.close()
    check("K1 made again as built", same == 10 and hits > 500, "%d of 10 rounds, %d rows found" % (same, hits))
    check("K2 saved and opened", saved == 10 and built == 10, "by W %d, by --write-index %d of 10" % (saved, built))

    first = int(h.line("D GET 0 0 0")[6:].split(",")[0])
    before = h.answers()
    h.ok("SQL 0 DELETE FROM notes WHERE id = %d" % first)               # the last row goes into its place
    moved = h.line("G 0 %d" % first)
    check("K3 rows by number", wrong == 0 and asked > 1000 and moved == "E the rows were changed since",
          "%d asked, %d wrong; one that moved: %s" % (asked, wrong, moved))
    drop(h, first)                                                      # the pieces of its body too
    put(h, rnd, first, rows[first])

    asks = ["N", "N x", "N 7", "N -1", "N 0 0", "W 0 y.csidx", "W 0 y.csidx\tnone.snap", "W 7 y.csidx\t0.snap",
            "W 0 no/such/folder/y\t0.snap", "G", "G x", "S 10 GET 0 0 0", "S x GET 0 0 0", "P \"a", "P kiln", "P"]
    said = [early] + [h.line(x) for x in asks]
    rid = max(rows)
    h.ok("INSERT 0 0 " + ",".join(map(esc, cells(rid, rows[rid][:2] + [""] + rows[rid][3:]))))
    said.append(h.line("N 0"))
    taken = [r[:60] for r in said if not r.startswith("E ") or len(r) < 5]
    check("K5 refusals", not taken and h.answers() == before, "%d refused, the last with: %s%s" % (
        len(said) - len(taken), said[-1], "; TAKEN %s" % taken if taken else ""))

    drop(h, rid)
    stale = h.answers()
    found = next(r for r in sorted(rows) if "kiln" in rows[r][2].split())
    rows_file(os.path.join(d, "rows"), {r: v for r, v in rows.items() if r != found})
    u = Host(d, "rows")
    short = u.answers() != before
    u.close()
    h.line("N 0")
    old = Host(d, "idx:9.csidx", "--db")
    h.ok("SAVE 0 later.snap")
    old.ok("LOAD later.snap")
    late = old.answers() != h.answers()
    old.close()
    h.close()
    return {"a row left out": short, "a row changed after N": stale == before, "an index of before": late}


def snippets(d, control=None):
    """K4: (how many, how many differ from FTS5's, the first that does)."""
    rnd, n, differ, first = random.Random(7), 0, 0, ""
    con = sqlite3.connect(":memory:")
    con.execute("CREATE VIRTUAL TABLE t USING fts5(b, tokenize=\"porter unicode61 tokenchars '_'\")")
    h = Host(d, "none", "--db", *(["--control", control] if control else []))
    tables(h)
    for rid in range(1, 301):
        body = text(rnd, rnd.randrange(1, 90))
        h.ok("INSERT 0 0 " + ",".join(map(esc, cells(rid, ["", "", body, "", "note", ""]))))
        con.execute("INSERT INTO t (rowid, b) VALUES (?, ?)", (rid, body))
    for q in ASKED:
        said = h.line("P " + q)
        if not said.startswith("P "):
            return n, n + 1, said
        for rid, want in con.execute("SELECT rowid, snippet(t, 0, '[', ']', '…', 14) FROM t WHERE t MATCH ?", (q,)):
            got = h.line("S 10 GET 0 0 %d" % (rid - 1))
            n += 1
            if got != "S " + want.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r"):
                differ += 1
                first = first or "%s: %s, not %s" % (q, got[:90], want[:90])
    h.close()
    return n, differ, first


def checksum(b):
    """Of an index file: what stands behind the header, the header's other fields, five letters (host/idxfile.c)."""
    h = 1469598103934665603
    for x in bytes(b[48:]) + bytes(b[:24]) + bytes(b[32:48]) + b"CSIDX":
        h = (h ^ x) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return struct.pack("<Q", h)


def damaged(d):
    """K6: every spoiled file is opened by a process of its own."""
    whole, rnd = open(os.path.join(d, "small.csidx"), "rb").read(), random.Random(5)
    spoiled = [(i, "byte %d" % i) for i in range(48)]
    spoiled += [(i, "byte %d" % i) for i in sorted(rnd.sample(range(48, len(whole)), min(PLACES, len(whole) - 48)))]

    def start(name, data, lines=b""):
        path = os.path.join(d, "bad%s.csidx" % name)
        with open(path, "wb") as f:
            f.write(data)
        p = subprocess.run([HOST, "idx:" + path], input=lines, capture_output=True, timeout=60)
        os.remove(path)
        return p.returncode, p.stdout, p.stderr

    def one(item):
        i, name = item
        b = bytearray(whole)
        b[i] ^= 1 << random.Random(i).randrange(8)
        code, out, err = start("a%d" % i, bytes(b))
        refused = code == 1 and not out and len(err) > 20
        if i < 48 and i // 8 in (0, 3):                   # the magic, or the checksum itself: nothing to put right
            return refused, True
        b[24:32] = checksum(b)
        code, out, err = start("b%d" % i, bytes(b), b"".join(b"M 9 %s\n" % q.encode() for q in ASKED[:6]) + b"G 0 1\n")
        return refused, code in (0, 1) and (code == 0) == out.startswith(b"ready")

    with ThreadPoolExecutor(6) as pool:
        got = list(pool.map(one, spoiled))
    cut = [start("c%d" % k, x) for k, x in enumerate((b"", whole[:47], whole[:48], whole[:-1], whole + b"\0"))]
    refused, alive = sum(a for a, _ in got), sum(b for _, b in got)
    known = checksum(whole) == whole[24:32]
    check("K6 damaged files", known and refused == len(got) == alive and all(c[0] == 1 and c[2] for c in cut),
          "%d of %d refused, %d of %d without a crash when the checksum is put right, %d of 5 of a wrong length "
          "refused%s" % (refused, len(got), alive, len(got), sum(c[0] == 1 for c in cut),
                         "" if known else "; the checksum is not the one this check works out"))


def page(d):
    """K7: `...` in a reply stands for anything."""
    text_, n, wrong = open(PAGE, encoding="utf-8").read(), 0, []
    for rows, block in zip(("none", "idx:notes.csidx"), re.findall(r"(?s)```\n(.*?)```", text_)):
        h, asks = Host(d, rows, "--db"), re.split(r"(?m)^> ", block)[1:]
        for ask in asks:
            sent, *want = ask.rstrip("\n").split("\n")
            h.p.stdin.write(sent.encode() + b"\n")
            h.p.stdin.flush()
            for w in want:
                got = h.p.stdout.readline().decode().rstrip("\r\n")
                n += 1
                if not re.fullmatch(re.escape(w).replace(r"\.\.\.", ".+"), got):
                    wrong.append("%s: %s, not %s" % (sent[:40], got[:80], w[:80]))
        h.close()
    check("K7 the page's examples", n == 15 and not wrong, "%d replies %s" % (n, "; ".join(wrong)))


def main():
    t0, d = time.time(), tempfile.mkdtemp(prefix="keep")
    try:
        seen = rounds(d)
        n, differ, first = snippets(d)
        check("K4 snippets as FTS5's", n > 300 and not differ, "%d, %d differ %s" % (n, differ, first))
        faulty = snippets(d, "tri3")[1]
        check("K8 controls", all(seen.values()) and faulty > 0, "%s; %d of the faulty snippets differ" % (
            ", ".join(k + (" seen" if v else " NOT SEEN") for k, v in seen.items()), faulty))
        page(d)
        rows_file(os.path.join(d, "few"), {i: [text(random.Random(i), 3), "", text(random.Random(-i), 9), ""]
                                           for i in range(1, 30)})
        Host(d, "few", "--write-index", "small.csidx").close()
        damaged(d)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print("keep_check: %s (%.0f s)" % ("FAIL " + ", ".join(bad) if bad else "PASS", time.time() - t0))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
