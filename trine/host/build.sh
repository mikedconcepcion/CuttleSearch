#!/bin/sh
# Build cuttlesearch-host (steps 3a and 3b) and the programs it runs, into ../build:
#   sh host/build.sh   -> ../build/cuttlesearch-host.exe, build.tbin, merge.tbin, qtok.tbin, find.tbin, snip.tbin
# TRINE_SRC names the Trine checkout (default: beside this repo); its library comes from `./build.sh lib` there.
# TRINE_KIT=DIR (Trine Phase 135) builds from Trine's release kit instead, and reads no file of Trine's tree: the
# header is DIR/include/trine.h, the engine DIR/lib/libtrine.a, the assembler DIR/bin/trine.
# CuttleDB (step 3c, `filter=`) is linked as its library: CDB_KIT=DIR names one (DIR/lib/libcuttledb.a,
# DIR/include/cdb.h; CuttleDB's EMBED1.md); otherwise it is built from CDB_SRC, the CuttleDB checkout (default:
# beside this repo), with its host/build.sh (once) and host/lib.sh.
# CS_DB=none builds ../build/cuttlesearch-host-nodb with no database: nothing of CuttleDB is read.
# CC defaults to gcc (on Windows, MSYS2's mingw64 gcc, not C:/MinGW's 32-bit one).
# HOST_NAME and HOST_CFLAGS build a variant beside it (step 4a-4h: one with undefined behaviour trapping).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out="$here/../build"
an="$here/../analyzer"
if [ -n "${TRINE_KIT:-}" ]; then
  [ -f "$TRINE_KIT/lib/libtrine.a" ] || { echo "host/build.sh: no kit at $TRINE_KIT" >&2; exit 1; }
  TRINE="$TRINE_KIT/bin/trine"; [ -f "$TRINE.exe" ] && TRINE="$TRINE.exe"
  TINC="$TRINE_KIT/include"; TLIB="$TRINE_KIT/lib/libtrine.a"
else
  TRINE_SRC=${TRINE_SRC:-$here/../../../Trine}
  [ -n "${TRINE:-}" ] || { TRINE="$TRINE_SRC/build/trine"; [ -f "$TRINE.exe" ] && TRINE="$TRINE.exe"; }
  [ -f "$TRINE" ] || { echo "host/build.sh: no $TRINE: build Trine first (./build.sh there)" >&2; exit 1; }
  TINC="$TRINE_SRC/src"; TLIB="$TRINE_SRC/build/libtrine.a"
fi
export TRINE
if [ "${CS_DB:-cuttledb}" = none ]; then
  # No database behind the host. nodb.c stands where filter.c does; no file of CuttleDB is read.
  DBSRC="$here/nodb.c"; DBINC=; DBLIB=; HOST_NAME=${HOST_NAME:-cuttlesearch-host-nodb}
else
  if [ -z "${CDB_KIT:-}" ]; then
    CDB_SRC=${CDB_SRC:-$here/../../../CuttleDB/trine}
    [ -f "$CDB_SRC/build/engine_img.c" ] || sh "$CDB_SRC/host/build.sh" >/dev/null
    sh "$CDB_SRC/host/lib.sh" >/dev/null
    CDB_KIT="$CDB_SRC/build/kit"
  fi
  [ -f "$CDB_KIT/lib/libcuttledb.a" ] || { echo "host/build.sh: no CuttleDB library at $CDB_KIT" >&2; exit 1; }
  DBSRC="$here/filter.c"; DBINC="-I$CDB_KIT/include"; DBLIB="$CDB_KIT/lib/libcuttledb.a"
fi
CC=${CC:-gcc}
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) NETLIB=-lws2_32 ;; *) NETLIB= ;; esac
mkdir -p "$out"
sh "$here/../index/build.sh" >/dev/null     # it assembles with $TRINE too
cat "$here/../query/qtok.tasm" "$an/tokenize.tasm" "$an/porter.tasm" "$an/uni61_tables.tasm" > "$out/qtok.tasm"
"$TRINE" asm "$out/qtok.tasm" -o "$out/qtok.tbin"
"$TRINE" asm "$here/../query/find.tasm" -o "$out/find.tbin"
cat "$here/../query/snip.tasm" "$an/tokenize.tasm" "$an/porter.tasm" "$an/uni61_tables.tasm" > "$out/snip.tasm"
"$TRINE" asm "$out/snip.tasm" -o "$out/snip.tbin"
[ -n "${TRINE_KIT:-}" ] || (cd "$TRINE_SRC" && ./build.sh lib >/dev/null)
# On Windows the host is linked whole (since 1.0.0): a host that needs
# libwinpthread-1.dll takes one planted in the current folder before the one on PATH.
# Off Windows -std=c11 alone hides the system calls the host uses.
case "$(uname -s)" in MINGW*|MSYS*) whole=-static ;; *) whole=-D_DEFAULT_SOURCE ;; esac
SRC="main index query memhost brainidx idxcheck api net wire followsrc follow linein idxfile bound stamp remake readrows kept snip keep"; MORE=; MCDEF=
files() { for f in "$@"; do printf '%s\n' "$here/$f.c"; done; }
# On Windows the file says what it is, and opens names in any script (app.rc, app.manifest).
RES=
case "$(uname -s)" in MINGW*|MSYS*)
  v=$(sed -n 's/^#define CS_VERSION "\([0-9.]*\).*/\1/p' "$here/api.h"); RES="$out/app.o"
  [ -n "$v" ] || { echo "host/build.sh: no CS_VERSION in host/api.h" >&2; exit 1; }
  (cd "$here" && ${WINDRES:-windres} "-DVERSION_TEXT=\\\"$v\\\"" "-DVERSION_NUMS=$(printf %s "$v" | tr . ,),0" app.rc -o "$RES") ;;
esac
$CC -std=c11 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes -O2 -g -I"$TINC" $DBINC $MCDEF \
    ${HOST_CFLAGS:-} $whole -o "$out/${HOST_NAME:-cuttlesearch-host}" $(files $SRC) "$DBSRC" $(files $MORE) $RES \
    $DBLIB "$TLIB" -lpthread -lm $NETLIB
echo "built $out/${HOST_NAME:-cuttlesearch-host}"
