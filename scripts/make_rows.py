#!/usr/bin/env python3
"""Make a rows file, what CuttleSearch builds its index from, out of your documents. Standard library only.

  python make_rows.py docs.jsonl docs.rows
      one JSON object a line: {"id": 1, "title": "...", "section": "...", "body": "...", "tags": "..."}
      Only "body" is needed ("text" does as well). Without "id" the line's place is taken: 0, 1, 2, ...
  python make_rows.py --sqlite app.db "SELECT id, title, '', body, tags FROM posts" docs.rows
      a query's five columns: id, title, section, body, tags. Any other database: write its rows as JSON lines.

Then: cuttlesearch-host docs.rows --http 8787
A title's words count 6 times a body's, a section's 3 and a tag's 2. A hit's "text" is the body.
"""
import json
import sqlite3
import struct
import sys


def text(v):
    if v is None:
        return b""
    if isinstance(v, (list, tuple)):
        v = " ".join(str(x) for x in v)
    return v if isinstance(v, bytes) else str(v).encode("utf-8", "replace")


def from_jsonl(path):
    with open(path, encoding="utf-8-sig") as f:
        place = 0
        for n, line in enumerate(f, 1):
            if not line.strip():
                continue
            try:
                d = json.loads(line)
            except ValueError as e:
                sys.exit("%s, line %d: not JSON (%s)" % (path, n, e))
            if not isinstance(d, dict) or ("body" not in d and "text" not in d):
                sys.exit('%s, line %d: an object with a "body" is wanted' % (path, n))
            yield (d.get("id", place), d.get("title"), d.get("section"), d.get("body", d.get("text")), d.get("tags"))
            place += 1


def from_sqlite(path, query):
    db = sqlite3.connect("file:%s?mode=ro" % path.replace("?", "%3f").replace("#", "%23"), uri=True)
    cur = db.execute(query)
    if len(cur.description) != 5:
        sys.exit("the query gives %d columns; five are wanted: id, title, section, body, tags" % len(cur.description))
    yield from cur


def main(argv):
    if len(argv) == 5 and argv[1] == "--sqlite":
        rows, out = from_sqlite(argv[2], argv[3]), argv[4]
    elif len(argv) == 3 and not argv[1].startswith("-"):
        rows, out = from_jsonl(argv[1]), argv[2]
    else:
        sys.exit(__doc__)
    done = []
    for r in rows:
        if isinstance(r[0], bool) or not isinstance(r[0], int) or not 0 <= r[0] < 2 ** 63:
            sys.exit("the id %r is not a whole number from 0 up" % (r[0],))
        done.append((r[0], [text(v) for v in r[1:]]))
    done.sort(key=lambda r: r[0])
    for a, b in zip(done, done[1:]):
        if a[0] == b[0]:
            sys.exit("the id %d is there twice" % a[0])
    with open(out, "wb") as f:
        for i, cols in done:
            f.write(struct.pack("<q", i) + b"".join(struct.pack("<I", len(c)) + c for c in cols))
    print("%d rows written to %s" % (len(done), out))


if __name__ == "__main__":
    main(sys.argv)
