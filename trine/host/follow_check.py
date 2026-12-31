"""An index that follows a CuttleDB table: is it right, soon, and undisturbed by whatever happens to the database?

    python -I host/follow_check.py [PART ...] [--control NAME]     (after host/build.sh; a CuttleDB server's program is
                                                                    CUTTLEDB_SERVER_BIN, CS_HOST names the host)

right   after random inserts, updates, deletes and transactions, half of them rolled back, each reply is byte for byte
        that of a host started on a file of the same rows; so too for an index with a condition and one with other names
soon    how long after a write a search shows it, 5,000 rows of 100 words; large: 20,000
load    searches while the 5,000 rows change without a pause
faults  server killed and back, idle time of a second, table dropped, remade, emptied, a column gone, a table too large
start   what cannot work ends at the start, with the reason
quiet   nothing changes: next to no processor time
grow    400 rounds: the memory does not grow
A control plants a fault; its part must fail, and then the run exits 0."""
import os
import random
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from followrig import WSL, Db, Host, again, free_port, rows_file, used  # noqa: E402

CONTROLS = {"follow-deaf": "soon", "follow-nopoll": "faults", "follow-comma": "right", "follow-keep": "right",
            "follow-leak": "grow"}
control, bad, tmp = "", 0, tempfile.mkdtemp(prefix="follow")
BITS = [",", ";", "[", "]", "]\n", "\\", "\\N", "\\E", "\n", "\r", '"', "'", "%", "\t", "\x1f", "\x01", "é", "漢字",
        "😀", "a,b;c]", "1.5", "-", "_"]


def say(ok, what, more=""):
    global bad
    bad += not ok
    print("  %s %s%s" % ("ok  " if ok else "FAIL", what, "  [%s]" % (more,) if more != "" else ""), flush=True)


def host(source, *args, env=None):
    return Host(source, *(list(args) + (["--control", control] if control else [])), env=env)


def words(rng, n, vocab=None):
    return " ".join(rng.choices(vocab, k=n)) if vocab else " ".join(
        "".join(rng.choices("abcdefghijklmnoprstuvw", k=rng.randint(3, 9))) for _ in range(n))


def fill(db, table, n, seed=1, per=100):
    """n rows of per words in a new table (id, body); returns the generator and the words."""
    rng = random.Random(seed)
    v = words(rng, 20000).split()
    db.q("CREATE TABLE %s (id INTEGER PRIMARY KEY, body TEXT)" % table)
    for i in range(0, n, 50):
        db.q("INSERT INTO %s VALUES %s" % (table, ",".join("(%d,'%s')" % (j + 1, words(rng, per, v))
                                                           for j in range(i, min(n, i + 50)))))
    return rng, v


def right():
    rng, db = random.Random(7), Db()
    vocab = words(rng, 60).split()
    db.line("OPEN")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, title TEXT, section TEXT, body TEXT, tags TEXT, stars REAL, "
         "who TEXT)")
    db.q("CREATE TABLE posts (labels TEXT, k INTEGER PRIMARY KEY, story TEXT, headline TEXT)")
    notes, posts = {}, {}

    def text():
        if rng.random() < 0.1:
            return rng.choice([None, "", "]", "\\", ",", ";"])
        return "".join(rng.choice(BITS) if rng.random() < 0.25 else " " + rng.choice(vocab)
                       for _ in range(rng.randint(1, 30)))

    def change(rows, name, cols, key):
        """One statement on the table and on the check's copy of its rows."""
        what = rng.random()
        if what < 0.5 or not rows:
            i = rng.randrange(3000) if rng.random() < 0.95 else rng.randrange(2 ** 53 - 1)
            if i in rows:
                return
            new = cols()
            db.q("INSERT INTO %s (%s, %s) VALUES (?%s)" % (name, key, ", ".join(new), ", ?" * len(new)), i,
                 *new.values())
            rows[i] = new
        elif what < 0.75:
            i, new = rng.choice(list(rows)), cols()
            c = rng.choice(list(new))
            db.q("UPDATE %s SET %s = ? WHERE %s = ?" % (name, c, key), new[c], i)
            rows[i] = dict(rows[i], **{c: new[c]})
        else:
            i = rng.choice(list(rows))
            db.q("DELETE FROM %s WHERE %s = ?" % (name, key), i)
            del rows[i]

    def note():
        return {"title": text(), "section": text(), "body": text(), "tags": text(), "stars": rng.randint(0, 9) / 2,
                "who": rng.choice(["ana", "b\\n", "it's"])}

    def post():
        return {"labels": text(), "story": text(), "headline": text()}

    for _ in range(200):
        change(notes, "notes", note, "id")
    at = "cuttledb:127.0.0.1:%d/" % db.port
    h = host(at + "notes", "--index", "some=" + at + "notes?where=stars >= 2 AND who = 'b\\n'",
             "--index", "posts=" + at + "posts?id=k&title=headline&body=story&tags=Labels")
    if h.rows < 0:
        return say(False, "right: the host starts", h.err[:2])
    asks = ["/search?k=100&q=" + "+".join(rng.sample(vocab, rng.randint(1, 4))) for _ in range(24)]
    asks += ["/search?k=100&match=%22" + "%20".join(rng.sample(vocab, 2)) + "%22" for _ in range(6)]
    asks += ["/search?k=100&match=%22" + w[:3] + "%22*" for w in vocab[:6]] + ["/search?k=100&q=a", "/search?k=100&q=N"]
    differ, hits, undone, slowest = 0, 0, 0, 0.0
    rounds = 12 if control else 150
    for r in range(rounds):
        tx = rng.random() < 0.4
        keep = (dict(notes), dict(posts))
        if tx:
            db.q("BEGIN")
        for _ in range(rng.randint(1, 12)):
            if rng.random() < 0.75:
                change(notes, "notes", note, "id")
            else:
                change(posts, "posts", post, "k")
        if tx and rng.random() < 0.5:
            db.q("ROLLBACK")
            notes, posts, undone = keep[0], keep[1], undone + 1
        elif tx:
            db.q("COMMIT")
        four = [{i: tuple(n[c] for c in ("title", "section", "body", "tags")) for i, n in rows.items()} for rows in
                (notes, {i: n for i, n in notes.items() if n["stars"] >= 2 and n["who"] == "b\\n"})]
        four.append({i: (p["headline"], "", p["story"], p["labels"]) for i, p in posts.items()})
        files = [os.path.join(tmp, "%d.rows" % j) for j in range(3)]
        for f, rows in zip(files, four):
            rows_file(f, rows)
        ref = Host(files[0], "--index", "some=" + files[1], "--index", "posts=" + files[2])
        all_ = [a + "&index=" + x for a in rng.sample(asks, 14) for x in ("default", "some", "posts")]
        want = [ref.get(a) for a in all_]
        ref.kill()
        hits += sum(w.count(b'"score"') for w in want)
        t = h.until(lambda: all(h.get(a) == w for a, w in zip(all_, want)), 12 if WSL else 3)      # WSL 1 stalls 5 s
        if t is None:
            differ += 1
            two = next(((a, g, w) for a, w in zip(all_, want) for g in [h.get(a)] if g != w), None)
            print("    round %d: %s" % (r, "right in the end" if not two else "%s: %d bytes, not %d: %r, not %r" % (
                two[0], len(two[1]), len(two[2]), two[1][-90:], two[2][-90:])))
        else:
            slowest = max(slowest, t)
    # An open transaction's text is found, as CuttleDB shows it to everyone, and is gone after the ROLLBACK; with a
    # CuttleDB that does not tell of an UPDATE it takes back, it stays
    back = 0
    for col in ("title", "body", "tags"):
        i = rng.choice(list(notes))
        db.q("BEGIN")
        db.q("UPDATE notes SET %s = 'zqzopen' WHERE id = ?" % col, i)
        seen = h.until(lambda: h.ids("zqzopen") == [i], 12 if WSL else 3) is not None
        db.q("ROLLBACK")
        back += seen and h.until(lambda: h.ids("zqzopen") == [], 12 if WSL else 3) is not None
    say(back == 3, "right: an UPDATE seen inside a transaction is gone from the searches after its ROLLBACK",
        "%d of 3" % back)
    say(not differ and hits > 20000 * rounds / 150 and (undone > 10 or control), "right: %d rounds on two tables, "
        "three indexes, 42 searches each: %d differ" % (rounds, differ),
        "%d hits, %d transactions undone, the slowest round "
        "right after %.0f ms" % (hits, undone, slowest * 1e3))
    say(h.state() == h.state("some") == h.state("posts") == "live" and not h.err, "right: live, nothing complained of",
        h.err[:2] or "")
    h.kill()
    db.kill()


def soon(n=5000, most=300):
    db = Db()
    db.line("OPEN")
    rng, _ = fill(db, "docs", n)
    h, took = host("cuttledb:127.0.0.1:%d/docs" % db.port), []
    time.sleep(1.5)
    many = 4 if control else 40                                 # deaf, it finds none: five seconds each
    for i in range(many):
        w, r = "zq%dq" % i, rng.randint(1, n)
        db.q("UPDATE docs SET body = ? WHERE id = ?", w + " " + words(rng, 99), r)
        took.append(h.until(lambda: h.ids(w) == [r], 5) or 5.0)
        time.sleep(took[-1] * 1.1)                              # the round's rest is over
    took.sort()
    mid = took[many // 2] * 1e3
    say(mid <= most, "soon: %d rows: a write is found after %.0f ms, the middle of %d (at most %d)"
        % (n, mid, many, most), "fastest %.0f, slowest %.0f; start %.0f ms" % (took[0] * 1e3, took[-1] * 1e3,
                                                                                h.took * 1e3))
    h.kill()
    db.kill()


def large():
    soon(20000, 1000)


WRITER = """
import sys; sys.path.insert(0, %r)
from followrig import Db
db = Db.__new__(Db); db.port, db.args, db.s = %d, [], None
i = 0
while True:
    i += 1
    db.q("UPDATE docs SET body = ? WHERE id = ?", "tick%%d " %% (i // 20) + "some other words " * 30, i %% 5000 + 1)
"""


def load():
    db = Db()
    db.line("OPEN")
    fill(db, "docs", 5000)
    h = host("cuttledb:127.0.0.1:%d/docs" % db.port)
    three = "+".join(words(random.Random(1), 20000).split()[2:5])           # words of the table (fill's vocabulary)
    out = {}
    for name in ("quiet", "changing"):
        w = subprocess.Popen([sys.executable, "-c", WRITER % (os.path.dirname(os.path.abspath(__file__)), db.port)]) \
            if name == "changing" else None
        time.sleep(1.0)
        took, wrong, seen, end = [], 0, set(), time.perf_counter() + 8
        while time.perf_counter() < end:
            t = time.perf_counter()
            r = h.get("/search?k=3&match=%22tick%22*" if len(took) % 2 else "/search?k=10&q=" + three)
            took.append(time.perf_counter() - t)
            wrong += not r.endswith(b"]}\r\n") or (len(took) % 2 == 1 and name == "quiet" and b'"id"' not in r)
            if len(took) % 2 == 0:
                seen.add(r)
        if w:
            w.kill()
            w.wait()
        took.sort()
        out[name] = (len(took), wrong, len(seen)) + tuple(took[int(len(took) * x)] * 1e3 for x in (0.5, 0.99)) + (
            took[-1] * 1e3,)
    n, wrong, seen, mid, p99, worst = out["changing"]
    wrong += out["quiet"][1]
    say(not wrong and n > 500, "load: %d searches while every row changes: %d failed" % (n, wrong))
    say(p99 <= 25, "load: 99 of 100 answered within %.1f ms (at most 25)" % p99, "middle %.2f, worst %.1f; with "
        "nothing changing %.2f, %.1f, %.1f" % ((mid, worst) + out["quiet"][3:]))
    say(seen >= 10, "load: the index moved on meanwhile", "%d different answers" % seen)
    h.kill()
    db.kill()


def faults():
    wal = os.path.join(tmp, "wal")
    os.mkdir(wal)
    more = ["--wal-dir", wal, "--wal-sync", "always"]
    db = Db(args=more)
    db.line("OPEN")
    for t in ("spare", "notes"):
        db.q("CREATE TABLE %s (id INTEGER PRIMARY KEY, body TEXT)" % t)
    db.q("INSERT INTO notes VALUES (1, 'red boat'), (2, 'blue boat')")
    h = host("cuttledb:127.0.0.1:%d/notes" % db.port)

    def within(what, ok, seconds=4):
        t = h.until(ok, seconds)
        say(t is not None, "faults: " + what, "%.2f s" % t if t is not None else "not within %d s; %s, %s" % (
            seconds, h.state(), h.err[-1:]))

    db.kill()
    within("server killed: said on /health", lambda: h.state() == "offline")
    say(h.ids("boat") == [2, 1] or h.ids("boat") == [1, 2], "faults: and the last index still answers", h.ids("boat"))
    db = Db(db.port, more)
    db.q("INSERT INTO notes VALUES (3, 'green boat')")
    within("server back: followed again, a new row found", lambda: h.ids("green") == [3] and h.state() == "live")
    db.q("DROP TABLE spare")
    db.q("DROP TABLE notes")
    within("table dropped: nothing is found, and /health says so", lambda: not h.ids("boat") and h.state() == "missing")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT)")          # takes the number that spare had
    db.q("INSERT INTO notes VALUES (5, 'white boat')")
    within("table made again, under another number", lambda: h.ids("boat") == [5] and h.state() == "live")
    time.sleep(1.5)
    db.q("UPDATE notes SET body = 'black boat' WHERE id = 5")               # no other count, no other id: only told
    within("and it is that number's messages it hears", lambda: h.ids("black") == [5], 1)
    db.q("DROP TABLE notes")
    db.q("CREATE TABLE other (id INTEGER PRIMARY KEY)")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT)")
    db.q("INSERT INTO notes VALUES (5, 'grey boat')")                       # at once: as many rows, the same id
    within("dropped and remade at once, as many rows", lambda: h.ids("grey") == [5] and not h.ids("black"))
    db.q("DELETE FROM notes")
    within("emptied: nothing is found, and it is live", lambda: not h.ids("boat") and h.state() == "live")
    db.q("DROP TABLE notes")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, one TEXT, two TEXT)")
    db.q("INSERT INTO notes VALUES (1, 'red boat', 'x')")
    within("its text column gone: missing", lambda: h.state() == "missing" and not h.ids("boat"))
    db.q("DROP TABLE notes")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT)")
    db.q("INSERT INTO notes VALUES (1, 'small boat')")
    within("and back", lambda: h.ids("boat") == [1])
    for i in range(0, 800):                                                 # 800,000 different words: past the limit
        db.q("INSERT INTO notes VALUES (?, ?)", i + 10, " ".join("w%dx%d" % (i, j) for j in range(1000)))
    within("too large for an index: failed, the last one answers", lambda: h.state() == "failed" and h.ids("boat"), 8)
    db.q("DELETE FROM notes WHERE id >= 60")
    within("small enough again", lambda: h.state() == "live" and h.ids("w3x7") == [13] and not h.ids("w190x7"))
    print("    it wrote: " + " | ".join(e.decode().split(": ", 2)[2].strip()[:110] for e in h.err))
    h.kill()
    h = Host("cuttledb:127.0.0.1:%d/notes" % db.port, "--control", "follow-torn")       # each later index is damaged
    db.q("DELETE FROM notes WHERE id = 12")
    within("an index that does not load: failed, and the last one answers", lambda: h.state() == "failed" and
           h.ids("w3x7") == [13] and h.ids("w2x7") == [12] and h.p.poll() is None)
    print("    it wrote: " + " | ".join(e.decode().strip()[:160] for e in h.err))
    h.kill()
    db.kill()
    db = Db(args=["--idle-timeout-ms", "1000", "--auth", "pass-word"])
    db.line("OPEN"), db.line("OPEN")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, text TEXT)", db=1)
    db.q("INSERT INTO notes VALUES (1, 'red boat')", db=1)
    h = host("cuttledb:127.0.0.1:%d/notes?db=1" % db.port, env={"CUTTLEDB_TOKEN": "pass-word"})
    ok = 0
    for i in range(4):
        time.sleep(2.2)
        db.q("UPDATE notes SET text = ? WHERE id = 1", "boat%d" % i, db=1)
        ok += h.until(lambda: h.ids("boat%d" % i) == [1], 1) is not None
    say(ok == 4 and h.state() == "live" and not h.err, "faults: a server that closes the quiet after a second, a "
        "password, database 1: each of 4 changes found", h.err)
    h.kill()
    db.kill()


def start():
    db = Db(args=["--auth", "right-one"])
    db.line("OPEN")
    db.q("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT, n INTEGER)")
    db.q("CREATE TABLE two (id INTEGER PRIMARY KEY, a TEXT, b TEXT)")
    db.q("CREATE TABLE twice (k INTEGER, body TEXT)")
    db.q("INSERT INTO twice VALUES (1, 'a'), (1, 'b')")
    at, right_, cases = "cuttledb:127.0.0.1:%d/" % db.port, {"CUTTLEDB_TOKEN": "right-one"}, []
    for src, env, reason in (
            (at + "nope", right_, "no table nope"), (at + "notes", {"CUTTLEDB_TOKEN": "wrong-one"}, "password"),
            (at + "notes", {"CUTTLEDB_TOKEN": ""}, "auth"), (at + "notes?db=7", right_, "no such handle"),
            (at + "notes?title=nope", right_, "no column nope"), (at + "notes?title=n", right_, "not a TEXT column: n"),
            (at + "two", right_, "?body="), (at + "twice", right_, "?id="),
            (at + "twice?id=k", right_, "two rows have the id 1"),
            (at + "notes?where=(", right_, "CuttleDB answers"), (at + "notes?where=1%0a2", right_, "control byte"),
            (at + "notes?what=1", right_, "not what"), (at + "no-te", right_, "is wanted"),
            ("cuttledb:x", right_, "is wanted"),
            ("cuttledb:127.0.0.1:%d/notes" % free_port(), right_, "no CuttleDB answers")):
        t, h = time.perf_counter(), Host(src, env=env)
        h.p.wait(20)
        time.sleep(0.05)
        said = b"".join(h.err).decode()
        if h.rows != -1 or h.p.returncode != 1 or reason not in said or "right-one" in said or "wrong-one" in said:
            cases.append((src, h.rows, h.p.returncode, said[:200]))
    took = time.perf_counter() - t
    say(not cases, "start: 15 that cannot work: each ends with its reason, and never the password", cases or "")
    say(9 < took < 16, "start: with no server it tries for ten seconds", "%.1f s" % took)
    db.kill()


def quiet():
    db = Db()
    db.line("OPEN")
    fill(db, "docs", 5000)
    h = host("cuttledb:127.0.0.1:%d/docs" % db.port)
    time.sleep(3)
    a, d = used(h.p.pid)[0], used(db.p.pid)[0]
    time.sleep(10)
    a, d = used(h.p.pid)[0] - a, used(db.p.pid)[0] - d
    say(a < 0.1 and h.state() == "live", "quiet: 10 s with no change take %.0f ms of processor time (under 100)"
        % (a * 1e3), "of the server %.0f" % (d * 1e3))
    h.kill()
    db.kill()


def grow():
    db = Db()
    db.line("OPEN")
    rng, vocab = fill(db, "docs", 2000, per=30)         # old words: new ones would make each index larger
    h, mem, missed = host("cuttledb:127.0.0.1:%d/docs" % db.port), {}, 0
    at = (8, 16) if control else (50, 100, 200, 300, 400)       # the planted leak takes 100 MB a round
    for i in range(1, at[-1] + 1):
        db.q("UPDATE docs SET body = ? WHERE id = ?", "zq%dq " % i + words(rng, 29, vocab), 1)
        missed += h.until(lambda: h.ids("zq%dq" % i) == [1], 3) is None
        if i in at:
            time.sleep(1.3)                             # an index put aside is freed within a second
            mem[i] = used(h.p.pid)[1] / 1e6
    first, last = mem[at[0]], mem[at[-1]]
    say(not missed and last <= first * 1.10, "grow: %.0f MB after %d rounds, %.0f after %d (at most 10%% more)"
        % (first, at[0], last, at[-1]), " ".join("%d: %.0f" % x for x in mem.items()) + "; %d missed" % missed)
    h.kill()
    db.kill()


if __name__ == "__main__":
    args = sys.argv[1:]
    if "--control" in args:
        i = args.index("--control")
        control = args[i + 1]
        del args[i:i + 2]
        args = args or [CONTROLS[control]]
    for part in args or ["right", "soon", "large", "load", "faults", "start", "quiet", "grow"]:
        globals()[part]()
    if any(again):
        print("    asked again under WSL after an empty reply: %d of a host on a file, %d of one that follows"
              % tuple(again))
    if control:
        print("%s: %s" % (control, "caught: PASS" if bad else "NOT CAUGHT: FAIL"))
        sys.exit(not bad)
    print("PASS" if not bad else "FAIL: %d" % bad)
    sys.exit(bad > 0)
