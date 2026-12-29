#!/bin/bash
# tcc_build.sh - builds tcc/ (the C compiler that runs on JG OS) from tcc_src/. Needs gcc and python3 on Linux or WSL.
# The results are in the repository, so this is only needed after a change in tcc_src/ or of the functions of the kernel.
set -e
cd "$(dirname "$0")"
SRC=$PWD/tcc_src; OUT=$PWD/tcc; TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
FLAGS="-I$SRC/jg -I$SRC -DONE_SOURCE=1 -DTCC_TARGET_PE -DTCC_TARGET_X86_64"
# 1. the same compiler for this computer
gcc -O1 -w $FLAGS -DCONFIG_TCCDIR="\"$OUT\"" "$SRC/tcc.c" -o "$TMP/xtcc" -ldl -lpthread
# 2. headers and libraries
rm -rf "$OUT/include" "$OUT/lib"; mkdir -p "$OUT/include" "$OUT/lib"
cp -r "$SRC"/win32/include/. "$OUT/include"; cp -r "$SRC"/include/. "$OUT/include"; cp "$SRC"/jg/include/* "$OUT/include"
cp ../Kernel/64bit/source/DriverKit.h "$OUT/include"      # drivers (.sys) and the kernel use the same definitions
python3 "$SRC/jg/mkdefs.py" "$OUT/lib"
X="$TMP/xtcc -B$OUT"
for f in jg/jgcrt.c jg/jgstart.c jg/jgwincrt.c jg/jgmath.c jg/jgextra.c jg/jgold.c jg/jggetc.c jg/jgjump.S win32/lib/libtcc1.c win32/lib/alloca86_64.S win32/lib/chkstk.S; do
    b=$(basename "$f"); $X -c "$SRC/$f" -o "$TMP/${b%.*}.o"
done
"$TMP/xtcc" -ar "$OUT/lib/libtcc1.a" "$TMP"/*.o
# 3. the compiler compiles itself for JG OS
$X $FLAGS "$SRC/tcc.c" "$SRC/jg/jgtcc.c" -o "$OUT/tcc.exe"
rm -f "$OUT/tcc.def"
cp "$SRC/COPYING" "$OUT/COPYING"
rm -rf "$OUT/examples"; cp -r "$SRC/jg/examples" "$OUT/examples"
ls -l "$OUT/tcc.exe" "$OUT/lib/libtcc1.a"
