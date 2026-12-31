# Deploying CuttleSearch

CuttleSearch is one program, `cuttlesearch-host`, and the four small `.tbin` files it reads from its own folder. Take
them from the [releases](https://github.com/mikedconcepcion/CuttleSearch/releases/latest) or
[build them](https://mikedconcepcion.github.io/CuttleSearch/docs/build.md#build). There is nothing else to install. This page is about keeping it running
and putting it on the internet safely.

## 1. Say where the documents are

The index comes from a file you prepare beforehand, or from a CuttleDB table that the server follows. No request can
change it.

- **From your own documents:** `python scripts/make_rows.py docs.jsonl docs.rows` (JSON lines, or an SQLite query).
- **From a CuttleDB table, live:** no file. The source is `cuttledb:127.0.0.1:7780/notes`, and the index is made again
  when the table changes ([how](https://mikedconcepcion.github.io/CuttleSearch/docs/api.md#data-lifecycle)).
- **From CuttleDB, as a file:** a snapshot. Column 0 of its first table is the text; the other columns can be used in `filter=`.

```bash
cuttledb-server --port 7780 &
printf 'OPEN\nCREATE 0 docs body:2,kind:2,year:0\nINSERT 0 0 the quick brown fox,news,2024\nINSERT 0 0 a lazy dog\\, by the river,blog,2025\nSAVE 0 index.snap\nCLOSE 0\n' \
  | nc 127.0.0.1 7780
```

A comma inside a text is written `\,`. The column types are numbers: 0 a whole number, 2 text.

To update a file's index, make the new file, then start the service again. For no pause at all, start a second one on
another port, wait for its `/health`, and move the proxy over. A followed table needs none of this.

## 2. Run it

```bash
cuttlesearch-host docs.rows --http 8787                        # this machine only
cuttlesearch-host snap:index.snap --http 0.0.0.0:8787          # every address: only behind a proxy or a firewall
cuttlesearch-host docs.rows --http 8787 --index posts=posts.rows
CUTTLEDB_TOKEN=... cuttlesearch-host cuttledb:127.0.0.1:7780/notes --http 8787      # a table; a password if it has one
```

It prints `ready` with the number of rows and then `listening 127.0.0.1 8787`.

## 3. systemd

```bash
sudo useradd --system --no-create-home cuttle
sudo install -d /opt/cuttlesearch
sudo install -m755 trine/build/cuttlesearch-host-nodb /opt/cuttlesearch/cuttlesearch-host
sudo install -m644 trine/build/*.tbin docs.rows /opt/cuttlesearch/
sudo cp deploy/cuttlesearch.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now cuttlesearch
```

To follow a CuttleDB table, name it in `ExecStart` in place of `docs.rows`. A password goes in a file that only root can
read, holding the line `CUTTLEDB_TOKEN=...`, and the unit names it with `EnvironmentFile=/etc/cuttlesearch.env`. The two
services can start in any order: CuttleSearch waits ten seconds for the database, then ends, and systemd starts it again.

The unit runs as a user with no rights, on a file system it cannot write. One hardening switch must stay off:
`MemoryDenyWriteExecute`, because Trine compiles its programs in memory at the start.

## 4. Docker

```bash
docker build -f deploy/Dockerfile -t cuttlesearch:1.0.0 .      # after a Linux build of the README's steps
docker run --rm --read-only -p 127.0.0.1:8787:8787 -v "$PWD/docs.rows:/data/docs.rows:ro" cuttlesearch:1.0.0
```

## 5. On the internet: a proxy in front

CuttleSearch has no TLS, no passwords and no rate limit. [`nginx.conf`](https://github.com/mikedconcepcion/CuttleSearch/blob/v1.0.0/deploy/nginx.conf) is a template that adds them: it
ends TLS, limits each address to 10 searches a second, and passes the rest to `127.0.0.1:8787`. A CDN in front works
too; search replies can be cached by their address.

What the program does for itself: 256 connections side by side, 10 seconds for a request to arrive, 5 seconds for a
client that stops reading, a request line of 8,192 bytes. So a slow client holds its own connection and no other's.

Pages of another site can read the replies only with `--allow-origin https://that.site` (or `any`).

## 6. What it can and cannot do

- **No request writes, loads or starts anything.** The files and tables are named on the command line, and CuttleSearch
  only reads them.
- The query is cleaned of control bytes, `"` and `\` (`q`) before it is used or sent back.
- Everything in the index can be found by whoever can reach the port. Put in it only what they may read.

## Before you open it

- [ ] The port is reachable only through the proxy (the default address does that on one machine).
- [ ] TLS, and a rate limit, at the proxy; a key there if the data is not public.
- [ ] A user with no rights, a read-only file system.
- [ ] `/health` watched, and its `follows` field too if a table is followed.
