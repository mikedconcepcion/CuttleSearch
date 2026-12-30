"""The tables and requests of the filter check, the same for the capture from 0.9
(filter09.py) and for the check of this host (filter_check.py). Everything here is written for this check: no
row comes from anywhere else, so the fixtures can be published."""
import random
import urllib.parse

Q = urllib.parse.quote

# ---- the small table: 8 rows, one deleted; rows of equal length tie on a text score (CuttleDB's difference 40)
SCHEMA = "body:2,kind:2,n:0,f:1,d:4"            # column 0 the text, then a string, an int, a float, a datetime
SMALL = [("the quick brown fox", "a", 5, 1.5, "2026-01-01"), ("lazy dog by the river", "b", 12, 2.5, "2026-02-01"),
         ("a brown dog and a brown cat", "a", 7, -1, "2026-03-01"), ("saturn has rings", "c", 0, 0, "2026-04-01"),
         ("fox fox fox", "b", 100, 1000, "2026-05-01"), ("nothing here", "a b", -3, 3, "2026-06-01"),
         ("brown", "A", 5, 5, "2026-07-01"), ("the river fox swims", "c", 9, 9, "2026-08-01"),
         ("caf\u00e9 au lait \u00e9t\u00e9", "d", 50, 50, "2026-09-01")]
SMALL_DELETE = [3]                               # DELETE moves the last row into the slot

# ---- the larger table: 120 rows, every row a different number of words, so no two rows tie on a text score
VOCAB = ("amber birch cedar delta ember flint grove harbor iris juniper kelp lotus maple nectar onyx pebble quartz "
         "reed slate thistle umber violet willow xenon yarrow zephyr brook cliff dune fjord glade heath inlet marsh "
         "oasis prairie ridge summit tundra valley").split()
KINDS = ["a", "b", "c", "a b", "A", "long kind name", ""]


def tiefree():
    rng = random.Random(1203)
    rows = []
    for i in range(120):
        body = " ".join(rng.choice(VOCAB) for _ in range(i + 1))
        rows.append((body, rng.choice(KINDS), rng.randrange(-50, 151), rng.randrange(-5, 30),
                     "2026-%02d-%02d" % (rng.randrange(1, 13), rng.randrange(1, 29))))
    order = list(range(120))
    rng.shuffle(order)                           # long and short rows mixed through the slots
    return [rows[j] for j in order]


TIEFREE_DELETE = [17, 60, 3]


def wire_lines(rows, deletes, snap):
    L = ["OPEN", "CREATE 0 docs " + SCHEMA]
    L += ["INSERT 0 0 %s,%s,%d,%s,%s" % r for r in rows]
    L += ["DELETE 0 0 %d" % d for d in deletes]
    return L + ["SAVE 0 " + snap, "CLOSE 0"]


# ---- fixed cases: the query string after /search?   (the default index is the small table, index=b the larger)
def f(expr, **kw):
    return "&".join(["filter=" + Q(expr, safe="")] + ["%s=%s" % kv for kv in kw.items()])


def fixed_cases():
    C = [f("2>6"), f("2 > 6"), "q=brown&" + f("2>6"), "q=brown+fox&" + f("2>6"), "q=brown&" + f("2>6 OR 2<0"),
         "q=brown&" + f("2<0 OR 2>6"), "q=brown&" + f('2>6 AND 1="a"'), f('1="a"'), f('1="a b"'),
         "filter=1%3D%22a+b%22",
         f('1!="a"'), f("2>6 and 2<50"), f("(2>6"), f("9>1"), f("0>1"), f("1>1"), f("3>=2.5"), f('4>"2026-03-15"'),
         f("4>0"), f("2>6", k=2), f("2>-100", k=3), f("2>6", index="b"), f("2>6", index="nope"), "filter=",
         "q=&" + f("2>6"), f("2>6\\"), "filter=2%3E6%0ABSEARCH", f('0~"fox"'), "q=brown&" + f('0~"fox"'),
         f('0~"fox" AND 2>6'), "q=zzz&" + f("2>6"), "q=brown&" + f("(2>6"), f("2>6", mode="vector"),
         f("2>6", mode="bm25"),
         f("2>6 AND " * 150 + "2>6"), "q=the&" + f("2>-100", k=100), f("2=5"), f("3=1.5"), f('1="A"'), f("2>6)"),
         f("2>6 garbage"),
         # the brackets 0.9 puts round a filter
         f("2>6) OR (2<0"), "q=brown&" + f("2>6) OR (2<0"), f("((2>6))"), f("()"), f(")"), f("2>6 OR"),
         "q=fox&" + f("2>6 AND"),
         # every operator, on each kind of column
         f("2!=5"), f("2<=5"), f("2>=5"), f("2<5"), f("3<0"), f("3=1"), f("2>1e1"), f("2>+6"), f("2>-"), f("2>6.5"),
         f('1<"b"'), f('1>="b"'), f('1=""'), f('1="a" OR 1="b"'), f('1="a" AND 1="b"'), f('0="brown"'), f('0!="brown"'),
         f("4>1780000000000"), f("4<=1780000000000"), f('2="5"'), f("1=5"), f('1~"a"'), f("1~V[1|0]"), f("0~V[1|0]"),
         # spacing, case, stray bytes
         f("(2>6)AND(2<50)"), f("2>6AND 2<50"), f("  2>6  "), f("2>6 AND\t2<50"), f("2>6%"), "filter=2%3E6%7F",
         "filter=2%3E6%", "filter=2%3E6%4", "filter=%32%3E%36", "filter=2>6", 'filter=1="a"', "filter=2%3e6",
         f("2>6 AND (1=\"a\" OR 1=\"c\") AND 3<5"), f("2>6 OR 1=\"a\" AND 3<5"), f("(2>6 OR 1=\"a\") AND 3<5"),
         # with q
         "q=THE&" + f("2>-100"), "q=brown%22&" + f("2>6"), "q=caf%C3%A9&" + f("2>-100"), "q=river+fox&" + f('1="c"'),
         "q=brown&" + f('0~"fox" OR 2>50'), "q=fox&" + f("2>6", k=1), "q=fox&" + f("2>-100", k=2),
         "q=a&" + f("2>-100"), "q=brown&" + f("2>6", k="5x"), "q=brown&" + f("2>6", k=0),
         # a filter over 0.9's cap: cut at 1,025 bytes, and nothing after it is read
         "k=3&" + f("2>-100 OR " * 110 + "2>-100") + "&k=1&index=b",
         "index=b&" + f("2>-100 OR " * 110 + "2>-100") + "&q=amber",
         "filter=" + "2>6+" * 256 + "&k=2", "filter=" + "2>6+" * 256 + "+&k=2", "filter=" + "2>6+" * 256 + "++&k=2",
         # the larger table
         f("2>100", index="b"), f('1="a b"', index="b", k=100), "q=amber&" + f("2>0", index="b"),
         "q=amber+birch&" + f("2>0 AND 3<10", index="b", k=25), f('0~"cedar" AND 0~"delta"', index="b", k=5),
         "q=zephyr&" + f('1="long kind name"', index="b", k=100), f("2>-100", index="b", k=100)]
    return C


# ---- random requests on the larger table (index=b)
def rand_expr(rng, depth=0):
    r = rng.random()
    if depth < 3 and r < 0.30:
        sp = rng.choice([" ", " ", "  ", ""]) if rng.random() < 0.15 else " "
        return rand_expr(rng, depth + 1) + sp + rng.choice(["AND", "OR"]) + sp + rand_expr(rng, depth + 1)
    if depth < 3 and r < 0.40:
        return "(" + rand_expr(rng, depth + 1) + ")"
    op = rng.choice(["=", "!=", "<", "<=", ">", ">="])
    sp = rng.choice(["", "", " "])
    c = rng.random()
    if c < 0.35:
        return "2%s%s%s%d" % (sp, op, sp, rng.randrange(-60, 160))
    if c < 0.50:
        return "3%s%s%s" % (sp, op, rng.choice(["%d" % rng.randrange(-6, 31), "%.1f" % rng.uniform(-6, 30), "1e1"]))
    if c < 0.60:
        return "4%s%d" % (op, 1767225600000 + rng.randrange(0, 365) * 86400000)
    if c < 0.82:
        return '1%s%s"%s"' % (sp, op, rng.choice(KINDS + ["zz", "B"]))
    if c < 0.90:
        return '0~"%s"' % " ".join(rng.choice(VOCAB + ["nowhere"]) for _ in range(rng.randrange(1, 3)))
    return rng.choice(["7>1", "1>3", '2="x"', '4>"2026-05-05"', "0>1", '0="amber"', "2>", "~", '1="open', "5=5",
                       "1~V[1|0]"])


def rand_case(rng):
    e = rand_expr(rng)
    m = rng.random()
    if m < 0.03: e = e[:rng.randrange(0, len(e) + 1)]
    elif m < 0.05: e += rng.choice([" garbage", ")", " AND", "\\", "\n", " or 2>1", "(", "\x01"])
    elif m < 0.07: e = e.replace("AND", "and", 1)
    elif m < 0.08: e = (e + " AND ") * rng.choice([20, 60, 120]) + e
    safe = rng.choice(["", "", "()<>=!~|[]", '()<>=!~|[]"'])
    enc = Q(e, safe=safe)
    if rng.random() < 0.3: enc = enc.replace("%20", "+")
    parts = ["filter=" + enc, "index=b"]
    if enc and rng.random() < 0.40:              # q with no filter is not a filter request (q alone: step 3a's ranking)
        words = [rng.choice(VOCAB + ["nowhere", "AMBER", "the"]) for _ in range(rng.randrange(1, 4))]
        parts.append("q=" + "+".join(words))
    k = rng.choice([None, None, None, 1, 3, 5, 10, 25, 100, 0, "5x", 1000])
    if k is not None: parts.append("k=%s" % k)
    rng.shuffle(parts)
    return "&".join(parts)


def random_cases(seed=3, n=2000):
    rng = random.Random(seed)
    return [rand_case(rng) for _ in range(n)]


CAPS = {"q": 1025, "filter": 1025, "index": 32, "mode": 16}


def cut_long(query):
    """The request 0.9 is asked in place of one with a value longer than what 0.9 takes of it (step 3d).
    This host cuts such a value and reads on; 0.9 read nothing after it, so later parameters went unseen. Cut to
    what 0.9 takes, the same request is one both servers read to its end, and 0.9's answer to it is the oracle."""
    out = []
    for p in query.split("&"):
        key, eq, value = p.partition("=")
        out.append(key + eq + value[:CAPS[key]] if eq and key in CAPS else p)
    return "&".join(out)
