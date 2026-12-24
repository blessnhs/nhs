#!/bin/bash
# Builds jgrt.dll. See README.md.   usage: ./build.sh [all]      (needs clang++, lld-link, llvm-nm, llvm-dlltool, python3)
# STL = checkout of https://github.com/microsoft/STL, tag vs-2022-17.9    OUT = folder for the objects
export J=$(cd "$(dirname "$0")" && pwd) STL=${STL:-$HOME/STL} OUT=${OUT:-/tmp/jgrt}
S=$STL/stl
export F="-target x86_64-pc-windows-msvc -fms-compatibility-version=19.38 -std=c++20 -O2 -w -fms-extensions -nostdlibinc -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH -D_CRTBLD -D_VCRT_ALLOW_INTERNALS -DCRTDLL2 -D_CRTDATA2_IMPORT= -D_DLL -DNDEBUG -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -D_STL_WIN32_WINNT=0x0A00 -fexceptions -fcxx-exceptions -I$J/inc -I$S/inc -I$S/src"
mkdir -p $OUT/stl; cd $OUT
one() { clang++ $F -ferror-limit=8 -c $2 -o $1.o 2> $1.log || { echo "BAD $1"; grep error $1.log | head -4; }; }
export -f one
if [ "$1" = all ] || [ ! -f xlock.o ]; then
  # Two changes to the STL sources: the start-up objects of the streams must come after the streams themselves
  # (clang puts them into separate parts), and one line that clang refuses in wlocale.cpp is left out.
  for n in $(cat $J/src/stl.lst); do
    sed -e 's/^__PURE_APPDOMAIN_GLOBAL static _Init_/__PURE_APPDOMAIN_GLOBAL _Init_/' \
        -e '/^__PURE_APPDOMAIN_GLOBAL locale::id time_put<wchar_t>::id(0);/d' $S/src/$n.cpp > stl/$n.cpp
  done
  (cat $J/src/stl.lst | sed 's/.*/& stl\/&.cpp/'; echo "inst $J/src/inst.cpp") | xargs -P 2 -L1 bash -c 'one $0 $1'
fi
for n in crt win ppl eh; do echo "$n $J/src/$n.cpp"; done | xargs -P 2 -L1 bash -c 'one $0 $1'
python3 $J/src/link.py && cp jgrt.dll $J/../WinApps/jgrt.dll
