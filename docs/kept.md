# An index kept beside a database

Read this when your program keeps its texts in CuttleDB and wants to start without building the index again. It is for
programs that run `cuttlesearch-host` themselves and talk to it over standard input. The HTTP API ([HTTP API](https://mikedconcepcion.github.io/CuttleSearch/docs/api.md))
does not have these lines.

The program holds the database and the index in one process. A line `D` changes the database, a line `N` makes the
index again from its rows, and a line `W` saves that index beside a snapshot of the database. The next start reads both
files and builds nothing.

## The table

The rows to search are in table 0. CuttleSearch looks at the places of its columns, not at their names:

| column | holds |
|---|---|
| 0 | the row's number, a whole number that no other row has |
| 2, 6 | two short labels, such as a kind and a status. With more than 64 different ones in either, `G` knows no rows |
| 4 | a whole number of your own, such as a line in a file |
| 8, 9, 10, 11 | the four texts that are searched: title, part, body, tags |

The other columns are yours. A line of CuttleDB holds 64 KB, so a longer body goes on in table 6: the row's number, the
piece's number from 1 on, and the piece.

## A session

Start the program with no rows and with `--db`, which starts the database at once: `cuttlesearch-host /dev/null --db`
(on Windows `NUL`). What you send stands after `>`, and the reply follows.

```
> D OPEN
D +OK 0
> D CREATE 0 notes id:0,ref:0,kind:2,file:2,line:0,checked:2,status:2,flags:2,title:2,part:2,body:2,tags:2
D +OK 0
> D INSERT 0 0 1,1,note,kiln.md,1,,,,Kiln,Firing,The kiln fires overnight. Never open it above 80 degrees.,heat
D +OK 0
> D INSERT 0 0 2,2,note,clay.md,1,,old,,Clay,Storage,Clay dries in a week\, so wrap it well.,store
D +OK 1
> N 0
N 2
> M 5 "wrap" OR "overnight"
R 2 2 ...
> G 0 2 7
G 1 2,2,note,clay.md,1,,old,,Clay,Storage,Clay dries in a week\, so wrap it well.,store
G -
> P "kiln"
P 1
> S 10 GET 0 0 0
S The [kiln] fires overnight. Never open it above 80 degrees.
> D SAVE 0 notes.snap
D +OK 1
> W 0 notes.csidx	notes.snap
W ...
```

The next start reads the index from its file: `cuttlesearch-host idx:notes.csidx --db`.

```
> D LOAD notes.snap
D +OK 0
> M 5 "wrap" OR "overnight"
R 2 2 ...
> G 0 1
G 0 1,1,note,kiln.md,1,,,,Kiln,Firing,The kiln fires overnight. Never open it above 80 degrees.,heat
```

## The lines

| line | what it does |
|---|---|
| `N <handle>` | makes the index again from the rows of that database, on several threads when there are many. Until then searches see the index of before |
| `W <handle> <file>` TAB `<snapshot>` | saves the index `N` made last. The snapshot must be a `SAVE` of the same rows. A file name holds no tab |
| `G <handle> <number>...` | a line for each number: the row's place in the table and its columns as `GET` gives them, or `-` when no row has it |
| `P <match>` | the words and phrases to mark, written as in a line `M` |
| `S <column> <line>` | a snippet of that column of the row a `GET` returns: at most 14 words, found words in `[ ]`, as SQLite FTS5's `snippet` picks them. A text over 65,400 bytes is refused |

A line that cannot be done is answered `E` and a reason, and the program goes on. `--write-index FILE` saves the
index of a rows file or a snapshot in the same form, without the rows' numbers, so that a line `G` then says that it
knows no rows.

## What it does not do

- `W` writes the file in one go. To replace a file that another program may be reading, write a new one and rename it.
- The file has a checksum, which finds damage and is no signature. Take index files only from where you take programs.
- `N` reads every row. A table that changes all the time and must be searched as it changes is better followed on a
  CuttleDB server ([HTTP API](https://mikedconcepcion.github.io/CuttleSearch/docs/api.md#data-lifecycle)).
