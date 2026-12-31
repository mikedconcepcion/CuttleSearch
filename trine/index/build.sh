#!/bin/sh
# Build the index builder (build.tasm with the analyzer's tokenizer, stemmer and Unicode tables) and the merge.
#   sh index/build.sh      -> ../build/build.tbin, ../build/merge.tbin
# TRINE names the trine CLI (default: the Trine checkout beside this repo).
set -e
here=$(cd "$(dirname "$0")" && pwd)
an="$here/../analyzer"
TRINE=${TRINE:-$here/../../../Trine/build/trine.exe}
mkdir -p "$here/../build"
cat "$here/build.tasm" "$here/out.tasm" "$here/vec.tasm" "$an/tokenize.tasm" "$an/porter.tasm" "$an/uni61_tables.tasm" > "$here/../build/build.tasm"
"$TRINE" asm "$here/../build/build.tasm" -o "$here/../build/build.tbin"
echo "built $here/../build/build.tbin"
cat "$here/merge.tasm" "$here/merge_lib.tasm" "$here/vec.tasm" > "$here/../build/merge.tasm"
"$TRINE" asm "$here/../build/merge.tasm" -o "$here/../build/merge.tbin"
echo "built $here/../build/merge.tbin"
