# Changelog

All notable changes to CuttleSearch are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/), and since 1.0.0
CuttleSearch has a version line of its own (0.9.0 and before shared CuttleDB's).

## [Unreleased]

## [1.1.0] - 2026-12-31

### Fixed
- On Windows the program opens files and folders with names in any script. 1.0.0 answered "cannot open" when a name had
  letters outside the PC's own code page.

### Added
- An index can be saved and opened again, so that a program starts without building it: `--write-index FILE`, and
  `idx:FILE` in the place of the rows. A damaged file is refused at the start.
- For a program that keeps its texts in CuttleDB and runs `cuttlesearch-host` itself, five lines on its standard input:
  the index made again from the database's rows (`N`) and saved with them (`W`), rows by their numbers (`G`), and
  snippets with the found words marked (`P`, `S`). [An index kept beside a database](https://mikedconcepcion.github.io/CuttleSearch/docs/kept.md) has them with a session to follow.
- `--db` starts the database with the program, not at its first line.
- On Windows the program's file shows its name, version and origin in its Properties.

### Changed
- The program reads one more file from its folder, `snip.tbin`. Copy all five `.tbin` files when you move it.
- The released Linux program has everything linked in and no longer depends on the system's C library. 1.0.0's needed
  glibc 2.34 or newer.
- It is built with CuttleDB 1.2.0, whose saved files carry a checksum.

## [1.0.0] - 2026-12-31

A new engine, written in the assembly language of [Trine](https://github.com/mikedconcepcion/Trine). The HTTP API is
0.9.0's; how the server is started is new. See [Upgrading from 0.9.0](https://mikedconcepcion.github.io/CuttleSearch/docs/upgrading.md).

### Added
- `match=`: phrases and word beginnings (`"lazy dog"`, `"riv"*`), several joined by OR.
- Documents from any source: a rows file, and `scripts/make_rows.py` to make one from JSON lines or an SQLite query.
- An index that follows a CuttleDB table: `cuttledb:HOST:PORT/TABLE` in the place of a file. Changes show in searches a
  moment later, without a restart; `/health` says whether the table is followed.
- `--http [ADDR:]PORT`, `--index NAME=ROWS` (up to 8), `--allow-origin ORIGIN|any`.
- A build with no database in it (`CS_DB=none`).
- The whole source, the engine included.
- A collection too large for the server (about 3 million words) is refused at the start, with the limit named.

### Changed
- `q` ranks as SQLite's FTS5 does (its bm25, its word rules with Porter's endings), so the order of results can differ.
- The server listens on this machine only unless an address is given, and sends no `Access-Control-Allow-Origin`
  unless `--allow-origin` says so.
- The program is `cuttlesearch-host`; `cuttledb-server cuttlesearch.obin` is gone.
- The snapshot is named at the start; without one the server stops with a message.
- `mode=vector` and `mode=hybrid` are still answered with `501`; the message now says that they are not supported.

### Fixed
- One slow client held up every other. Now up to 256 connections are served side by side, each request within 10 s.
- A parameter after a value longer than its limit was ignored.
- The deployment guide's example made a number column and lost the text (`body:STRING`; it is `body:2`).

### Not carried over
- The in-browser kit (`wasm/`) and 0.9.0's program (`server/`) are not in this tree. They stay at the tag `v0.9.0`.

## [0.9.0] — 2026-06-06

Search depth release. The HTTP surface stays read-only by construction; this
cycle widens what a single read-only request can express.

### Added
- **Content in hits.** Every `/search` hit now carries the matched document's
  `text` — the indexed cell, JSON-escaped and snippet-capped (~280 bytes,
  UTF-8-boundary-safe) — alongside `id` and `score`. Results are usable
  without a second round-trip. No new wire verb, no write path.
- **Boolean `filter=` parameter.** `/search?filter=<expr>` accepts a Boolean
  expression over indexed columns (column-index-addressed predicates, `AND` /
  `OR` / parentheses, numeric and exact-match string equality), compiled to the
  read-only `BSEARCH` verb. Combine it with `q` for faceted ranking — the
  filter selects candidates, `q` ranks within them (RRF-fused) — or use it
  alone to retrieve every matching row.
- **Multi-index routing.** One process loads N named snapshots at boot
  (`default`, `b`, …), each into its own read-only handle; `/search?index=<name>`
  routes by name against a fixed in-memory roster. Unknown, empty, or absent
  names fall back to the default index, and the response echoes the `index` that
  actually answered. The name never touches the filesystem, so `index=../index`
  is harmless — path traversal is structurally impossible.

### Changed
- An empty `q=` supplied alongside a `filter` is now treated as *absent* (a
  filter-only request stays valid) rather than rejected.
- A malformed `k` (e.g. `k=5x`) honors its leading digits and no longer drops
  the parameters that follow it.

### Security
- Full source pass of every parse/route path — injection, path-traversal,
  length-bound, and overflow surfaces confirmed solid. The read-only-by-
  construction model is unchanged: no request path can mutate the index, touch
  the filesystem, or spawn a process.

## [0.8.0] — 2026-06-02

Initial public release: a read-only HTTP search API in pure OctoASM, shipped as
a copy-and-run binary (the shared `cuttledb-server` engine plus the assembled
`cuttlesearch.obin` program).

### Added
- `GET /health` — liveness probe returning service name and version.
- `GET` / `POST /search?q=<query>` — BM25 full-text ranking over a pre-built,
  read-only index snapshot loaded at boot.
- `GET /llms.txt` and `GET /mcp.json` — agent-discovery surfaces (spec-legal
  markdown billboard + machine-readable MCP tool descriptor).
- Embeddable WASM kit — the same engine compiled to WebAssembly runs ranked
  BM25 search in-process inside a Node or browser process, no server.
- Hardening built into the binary: read-only by construction, method allowlist,
  request-line size cap, query sanitization (control bytes / `"` / `\`
  stripped), structured JSON error envelopes, permissive CORS for a public
  read-only API.
