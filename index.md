# CuttleSearch

## What is CuttleSearch?

**CuttleSearch** is an open-source search server in one program. It reads your documents when it starts, builds an index
of their words in memory, and answers searches over HTTP as JSON, the likeliest document first. It can't change
anything, because no request writes a file or touches the index.

It exists because of the page that was there all along. Someone types *late refund delivery* into the search box on your
site and gets nothing, although you wrote the page that answers it last spring. Your page says "delivery" in one
paragraph and "refund" in another, and the box was looking for those three words in a row.

The usual cure is a search server with a machine of its own, settings to learn and a job that keeps feeding it copies.
That's a lot of furniture for one box.

## Who is it for?

- **Websites and documentation** that need a search box, with nobody keen to rent one. The
  [guide](https://mikedconcepcion.github.io/CuttleSearch/guides/website-search.md) has the whole of it, down to the page with the box.
- **Apps that have a database already**, whichever it is, with a text search that isn't good enough.
- **AI agents** that look things up in your documents and must not be able to change them.
- **Private documents.** They stay on the machine you run this on, and the program calls no one but the CuttleDB you
  point it at, if you do.

## When should you choose something else?

Choose another tool if your visitors misspell a lot, since a word has to be spelled as the page spells it. The same goes
for documents that aren't in English, because word endings follow English rules, and for more than about 3 million words
of text. [Every limit is below](#limits).

## Try it

Take the program for Windows or Linux from the
[releases](https://github.com/mikedconcepcion/CuttleSearch/releases/latest), unpack it, and run this in its folder:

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
./cuttlesearch-host-nodb docs.rows --http 8787       # built from source, it's in trine/build

# 3. search
curl "http://127.0.0.1:8787/search?q=late+refund+delivery&k=5"
```

```json
{"query":"late refund delivery","k":5,"index":"default","mode":"bm25","took_ms":0,"total":1,
 "hits":[{"id":1,"score":2.4643,"text":"If your delivery came late, write to us and we refund the shipping."}]}
```

Your documents are in SQLite? A query's five columns do instead of the first file:

```bash
python scripts/make_rows.py --sqlite app.db "SELECT id, title, '', body, tags FROM posts" docs.rows
```

## Follow a database table

If your documents live in [CuttleDB](https://mikedconcepcion.github.io/CuttleDB/) 1.1.0 or later, there's no file to
make, because you can name the table itself:

```bash
cuttlesearch-host-nodb cuttledb:127.0.0.1:7780/notes --http 8787
```

From then on the search box keeps up with the table. When you insert a row, change one or delete one, searches show it
a moment later, in about 0.2 seconds with 5,000 rows of 100 words each and 0.6 with 20,000. People go on searching while
the new index is made, and if the database goes away, the last index answers until it's back (`/health` says so).

CuttleSearch works with any database, and best with CuttleDB, the one whose tables it can follow. The
[options for a table](https://mikedconcepcion.github.io/CuttleSearch/docs/api.md#data-lifecycle) cover other column names and a condition on the rows.

## How fast is it?

Timed beside two strong tools on one desktop PC:

- Against Meilisearch over HTTP on two collections, half of the searches took 0.95 ms or less against 3.19, and 3.57
  against 8.10; memory 26 MB against 454, and 132 against 1,003. Meilisearch does more: typo tolerance, facets, updates
  while it runs.
- Against Tantivy in process, a search never seen before takes 1.5 to 1.9 times as long; a repeated one 0.02 to 0.80 of
  the time.
- It ranks as SQLite's FTS5 ranks, by the same bm25 and word rules, and is checked against it.
- It starts, builds its index of a few documents and answers in about 20 ms; the index of a large collection takes
  longer, since it is built at each start.

[Every figure, and how it was measured](https://mikedconcepcion.github.io/CuttleSearch/docs/benchmarks.md), is on a page of its own.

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

## How does it work?

The engine is written in the assembly language of [Trine](https://github.com/mikedconcepcion/Trine), a sandboxed virtual
machine that compiles it to machine code at start. The program around it, which reads files and speaks HTTP, is C. Words
are cut and ranked by the rules of SQLite's FTS5, and the engine's answers are checked against it.

## Questions people ask

### Is CuttleSearch free and open source?

Yes. CuttleSearch is open source under Apache-2.0, for commercial use too, and since 1.0.0 the whole source is public, the engine included.

### Does CuttleSearch need a database?

No. It reads a file made from JSON lines or from an SQLite query, and rows from any other database can be written as JSON lines. CuttleDB is the one database whose tables it can follow while they change.

### Can I use CuttleSearch on a static website?

Yes, if you have a machine that can run a program. The website stays static, and its search page asks CuttleSearch over HTTP. A host that only hands out files, such as GitHub Pages, can't run the search server itself.

### What is the difference between CuttleSearch and Meilisearch?

Meilisearch does more: it forgives typing mistakes, has facets and takes new documents while it runs. CuttleSearch only answers searches. In our timings of two collections it answered a single visitor faster and used far less memory, 26 MB against 454 on the smaller one.

### Does CuttleSearch forgive spelling mistakes?

No. It knows English word endings, so foxes finds fox, and it can search for the beginning of a word. A misspelled word finds nothing.

### Can someone change or delete my documents through CuttleSearch?

No request writes a file, changes the index or starts a program. Whoever can reach the server can search everything in the index, so put in it only what they may read.

### Can an AI agent use CuttleSearch?

Yes. An agent calls /search over HTTP and gets JSON. The server describes itself at /llms.txt and /mcp.json, and the agent can't change anything through it.

### How many documents can CuttleSearch hold?

About 3 million words in all, some 18 MB of text, and 180,000 different words in one collection. A server holds up to 9 collections.

### Which systems does CuttleSearch run on?

Windows and Linux on x86-64 processors. macOS and ARM are not tested.

## For AI agents and coding assistants

Every page here has a plain Markdown copy, and links to it. [llms.txt](https://mikedconcepcion.github.io/CuttleSearch/llms.txt) lists them all with a line on each, and
[llms-full.txt](https://mikedconcepcion.github.io/CuttleSearch/llms-full.txt) is the whole documentation in one file. A running server describes itself too, at
`/llms.txt` and `/mcp.json`.

CuttleSearch is made by The CuttleSearch Authors and open source under Apache-2.0: https://github.com/mikedconcepcion/CuttleSearch
