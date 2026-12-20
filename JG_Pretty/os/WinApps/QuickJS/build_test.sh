#!/bin/bash
set -e
cd /mnt/c/work/nhs/nhs/JG_Pretty/os/WinApps
FLAGS="-target x86_64-unknown-windows -ffreestanding -fno-stack-protector -fno-stack-check -mno-stack-arg-probe -mno-red-zone -fno-builtin -O2 -IQuickJS/compat -IQuickJS/src -D_GNU_SOURCE -DCONFIG_VERSION=\"2025\" -w"
clang $FLAGS -c -o QuickJS/qjs_compat.obj QuickJS/qjs_compat.c
clang $FLAGS -c -o QuickJS/cutils.obj QuickJS/src/cutils.c
clang $FLAGS -c -o QuickJS/dtoa.obj QuickJS/src/dtoa.c
clang $FLAGS -c -o QuickJS/libregexp.obj QuickJS/src/libregexp.c
clang $FLAGS -c -o QuickJS/libunicode.obj QuickJS/src/libunicode.c
echo "SMALL_OK"
clang $FLAGS -c -o QuickJS/quickjs.obj QuickJS/src/quickjs.c
echo "QUICKJS_ALL_OK"
