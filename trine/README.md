# CuttleSearch's engine and server

The engine is written in the assembly language of [Trine](https://github.com/mikedconcepcion/Trine), a sandboxed
virtual machine with a compiler inside. At start, Trine checks its five programs and compiles them to machine code. The
server around them (files, HTTP, worker threads) is C.

| folder | what is in it |
|---|---|
| `analyzer/` | words: Unicode 6.1 folding as SQLite's unicode61 does it, and Porter's endings |
| `index/` | `build` makes the index of a slice of the rows, `merge` joins the slices |
| `query/` | `qtok` cuts a query into words, `find` ranks the rows, `snip` cuts a snippet with the found words marked |
| `host/` | the server in C, its build script and its checks |

## Build

You need Python 3 and a C compiler, MSYS2's mingw64 `gcc` on Windows and `clang` on Linux (x86-64).

On Linux, first name the compiler, with a setting that Trine 1.1.2 leaves out and older systems such as Ubuntu 22.04
need:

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

`CS_DB=none` leaves CuttleDB out: that program is `cuttlesearch-host-nodb`, and what needs a database (`snap:FILE`,
`filter=`) is refused by name. Following a CuttleDB table (`cuttledb:HOST:PORT/TABLE`) needs a running CuttleDB, and
none built in.

## Check

`CS_HOST` names the program to check and `TRINE_SRC` Trine's checkout, both as full paths:

```bash
python -I host/list_check.py       # a word's kept list gives what walking the index gives
python -I host/phrase_check.py     # phrases, against a reference in Python
python -I host/heap_check.py       # the best rows, in order, for any number asked
python -I host/cover_check.py      # the rows of a query with no order
python -I host/live_check.py       # 6,000 HTTP requests answered as version 0.9 answered them (needs CuttleDB built in)
python -I host/filter_check.py     # `filter=`, the same way (needs CuttleDB built in)
python -I host/secure_check.py     # slow and idle clients, the origin header (needs CuttleDB built in)
python -I host/follow_check.py     # following a table: right, soon, through every fault (needs a CuttleDB server)
```

`follow_check` starts servers of its own from the program that `CUTTLEDB_SERVER_BIN` names; without it, from a CuttleDB
checkout beside this one. It takes about four minutes, or name one of its parts.

All their data is made up. Most take `--control NAME`, a fault put in on purpose: the check has to find it.

## Two rules the comments name

- **The hot-loop rule.** A loop that runs once a row keeps its references in `r16`, `r21` and `r28`. The compiler checks
  those once, before the loop, and not at every access.
- **The placement rule.** Where the compiled code falls in memory changes a query's time by up to 17%. New code goes
  after everything else in `find.tasm`.
