# CuttleSearch

[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)

**A search box that finds the page, in one small program.**

Hand it your documents, from any database or none, and it answers searches over HTTP with the best match first.

Works with any database, best with [CuttleDB](https://github.com/mikedconcepcion/CuttleDB) |
runs on [Trine](https://github.com/mikedconcepcion/Trine)

## The page was there all along

Someone types *late refund delivery* into the search box on your site and gets nothing, although you wrote the page that
answers it last spring. Your page says "delivery" in one paragraph and "refund" in another, and the box was looking for
those three words in a row.

The usual cure is a search server with a machine of its own, settings to learn and a job that keeps feeding it copies.
That's a lot of furniture for one box.

CuttleSearch is one program, with four small files beside it, that reads your documents, builds its index as it starts
and puts the pages that hold those words in order, the likeliest first.

## Who it's for

- Your website or your documentation needs a search box, and you'd rather not rent one.
- Your app has a database already, whichever it is, and its text search isn't good enough.
- Your AI agent has to look things up in your documents and must not be able to change them. No request here writes a
  file, changes the index or starts a program.
- Your documents are private. They stay on the machine you run this on, and the program calls no one but the CuttleDB
  you point it at, if you do.

It's the wrong tool if people misspell a lot, if your documents aren't in English (word endings follow English rules),
or if they hold more than about 3 million words. The [limits](#limits) have the rest.

## Try it

Take the program for Windows or Linux from the [releases](https://github.com/mikedconcepcion/CuttleSearch/releases), or
build it ([below](#build)), then:

```bash
# 1. your documents, one JSON object a line; only "body" is needed
cat > docs.jsonl <<'END'
{"id": 1, "title": "Returns", "body": "If your delivery came late, write to us and we refund the shipping."}
{"id": 2, "title": "Opening hours", "body": "We are open from nine to six, and on Saturdays until noon."}
{"id": 3, "title": "Gift cards", "body": "A gift card is good for two years.", "tags": ["gifts"]}
{"id": 4, "title": "Repairs", "body": "Bring the bicycle in and we look at it the same day."}
END
python scripts/make_rows.py docs.jsonl docs.rows

# 2. serve them
trine/build/cuttlesearch-host-nodb docs.rows --http 8787       # in a release's folder: ./cuttlesearch-host-nodb

# 3. search
curl "http://127.0.0.1:8787/search?q=late+refund+delivery&k=5"
```

```json
{"query":"late refund delivery","k":5,"index":"default","mode":"bm25","took_ms":0,"total":1,
 "hits":[{"id":1,"score":2.4643,"text":"If your delivery came late, write to us and we refund the shipping."}]}
```

Your documents are in SQLite?

```bash
python scripts/make_rows.py --sqlite app.db "SELECT id, title, '', body, tags FROM posts" docs.rows
```

## Follow a CuttleDB table

If your documents live in [CuttleDB](https://github.com/mikedconcepcion/CuttleDB) (1.1.0 or later), there's no file to
make, because you can name the table itself:

```bash
cuttlesearch-host-nodb cuttledb:127.0.0.1:7780/notes --http 8787
```

From then on the search box keeps up with the table. When you insert a row, change one or delete one, searches show it
a moment later, in about 0.2 seconds with 5,000 rows of 100 words each and 0.6 with 20,000. People go on searching while
the new index is made, and if the database goes away, the last index answers until it's back (`/health` says so).

It looks for columns named `id`, `title`, `section`, `body` and `tags`. Other names go behind a `?`, and so does a
condition on the rows, with the whole name in quotes: `"cuttledb:127.0.0.1:7780/notes?body=story&where=public=1"`. All
the options are in [docs/API.md](docs/API.md#data-lifecycle).

## Searching

| you want | ask |
|---|---|
| documents with any of these words, best first | `/search?q=fox+river` |
| a phrase, or the start of a word | `/search?match="lazy dog"` and `/search?match="riv"*` (URL-encoded) |
| only rows that pass a condition (CuttleDB snapshots) | `/search?q=river&filter=1="news"` (URL-encoded) |
| another collection of the same server | `/search?q=fox&index=posts` (started with `--index posts=posts.rows`) |

The whole contract is in [docs/API.md](docs/API.md); running it on a server in [deploy/DEPLOY.md](deploy/DEPLOY.md);
coming from 0.9 in [docs/UPGRADING.md](docs/UPGRADING.md).

## Options

```
cuttlesearch-host SOURCE --http [ADDR:]PORT [--index NAME=SOURCE]... [--allow-origin ORIGIN|any]

SOURCE is docs.rows, or snap:FILE (a CuttleDB snapshot), or cuttledb:HOST:PORT/TABLE (a table to follow)
```

It listens on this machine only (127.0.0.1) unless `ADDR` says otherwise. `--index` adds up to 8 named collections.
`--allow-origin` lets one site's pages (or any) read the replies in a browser.

## Speed

Timed beside two strong tools on one desktop PC. [docs/BENCHMARKS.md](docs/BENCHMARKS.md) has every figure and how it
was measured.

- Against Meilisearch over HTTP on two collections, half of the searches took 0.95 ms or less against 3.19, and 3.57
  against 8.10; memory 26 MB against 454, and 132 against 1,003. Meilisearch does more: typo tolerance, facets, updates
  while it runs.
- Against Tantivy in process, a search never seen before takes 1.5 to 1.9 times as long; a repeated one 0.02 to 0.80 of
  the time.
- It ranks as SQLite's FTS5 ranks, by the same bm25 and word rules, and is checked against it.
- It starts, builds its index of a few documents and answers in about 20 ms; the index of a large collection takes
  longer, since it is built at each start.

## Limits

- **The index lives in memory and is made whole.** From a file it is made at start, so new documents mean a new file and
  a restart, while a CuttleDB table's is made again after each change, beside the one that answers.
- About 3 million words in all (some 18 MB of text) and 180,000 different words a collection. Past that it refuses to
  start and says which limit it was.
- Full-text search only: no typo tolerance, no synonyms, English word endings only (Porter's rules), no vector search.
  `mode=vector` and `mode=hybrid` answer 501, as in 0.9.
- 256 connections at once, a request within 10 seconds, a request line of 8,192 bytes, 100 results.
- No TLS, passwords or rate limits of its own: put nginx or a CDN in front on the public internet.
- A word found in half of the documents or more weighs almost nothing, as in FTS5: its score prints as `0.0000`.

## Build

Any C compiler that speaks C11 (gcc from MSYS2 on Windows, clang on Linux) and Python 3. The checks are in
[trine/README.md](trine/README.md). On Linux, first name the compiler, with a setting that Trine 1.1.2 leaves out and
older systems such as Ubuntu 22.04 need:

```bash
printf '#!/bin/sh\nexec clang -D_DEFAULT_SOURCE "$@"\n' > trine-cc && chmod +x trine-cc && export CC="$PWD/trine-cc"
```

Then Trine, and CuttleSearch on it:

```bash
git clone --branch v1.1.2 https://github.com/mikedconcepcion/Trine
git clone https://github.com/mikedconcepcion/CuttleSearch
(cd Trine && ./build.sh)
cd CuttleSearch/trine
CS_DB=none TRINE_SRC=../../Trine sh host/build.sh                    # cuttlesearch-host-nodb: no database in it
TRINE_SRC=../../Trine CDB_SRC=../../CuttleDB/trine sh host/build.sh  # cuttlesearch-host: reads CuttleDB snapshots
```

The second needs a checkout of [CuttleDB](https://github.com/mikedconcepcion/CuttleDB) beside it. The whole build takes
about a minute and a half.

## What it's made of

The engine is written in the assembly language of [Trine](https://github.com/mikedconcepcion/Trine), a sandboxed virtual
machine that compiles it to machine code at start. The program around it (files, HTTP) is C, and the whole source is
here.

CuttleSearch doesn't need a database, and [CuttleDB](https://github.com/mikedconcepcion/CuttleDB) is the one it works
with best. It can follow a CuttleDB table as it changes, or read a snapshot and filter by its columns, and CuttleDB's
Python and JavaScript packages have a client for it (`CuttleSearchClient`).

## Licence

Apache-2.0 ([LICENSE](LICENSE)).
