# Upgrading from 0.9.0

1.0.0 answers the same HTTP API with a new engine. A client that works with 0.9.0 keeps working. How the server is
started has changed, and some rankings have.

## What you have to change

| 0.9.0 | 1.0.0 |
|---|---|
| `cuttledb-server cuttlesearch.obin` in the folder of `index.snap` | `cuttlesearch-host snap:index.snap --http 8787` |
| listens on every address, port 8787 | listens on this machine only; `--http 0.0.0.0:8787` for every address |
| `index_b.snap` beside it is the collection `b` | `--index b=snap:index_b.snap`; up to 8, any name |
| any web page may read the replies (`Access-Control-Allow-Origin: *`) | none may, unless `--allow-origin https://your.site`, or `any` as before |
| starts with no snapshot and answers every search with nothing | stops with a message |

Your snapshots open as they are. The text searched is column 0 of the snapshot's first table, as before.

**There is no in-browser kit for 1.0.0.** The one for 0.9.0 stays at the tag `v0.9.0` (`wasm/`).

## What you may notice

- **The order of results can differ.** `q` ranks as SQLite's FTS5 does. A word found in half of the documents or more
  weighs almost nothing, so its score prints as `0.0000`; it still finds its documents.
- `/health` has one more field, `"engine":"Trine 1.1.2"`.
- `filter=` on an index that did not come from a CuttleDB snapshot is a `400` that says so.
- New: `match=` takes phrases and word beginnings (`"lazy dog"`, `"riv"*`).
- New: documents without CuttleDB (`scripts/make_rows.py`).
- New: with CuttleDB 1.1.0 there's no snapshot to make and no restart. `cuttlesearch-host cuttledb:HOST:PORT/TABLE`
  follows a table as it changes.
- A slow or stalled client no longer holds up the others: up to 256 connections are served side by side, and each
  request has 10 seconds.
