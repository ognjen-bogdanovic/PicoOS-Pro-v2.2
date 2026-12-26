#!/bin/sh
# Rebuild and execute the real freestanding Browser/QuickJS objects as i386.
# Only qjs32_shim.c and qjs32_start.S are Linux test adapters; neither is
# linked into PicoOS.  Run with: sh tools/hosttest/test_i386.sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build_host/i386 build_host

make PRO=1 build/apps/browser.pico

CFLAGS="-m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie \
-fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
-nostdlib -nostdinc -w -Os -DPICO_FREESTANDING -DNDEBUG \
-DCONFIG_VERSION=\"2026-06-04\" -Iapps -Iapps/qjslibc/include \
-Iapps/quickjs -Iapps/qjslibc/math"

for src in browser_js_host qjs32_runtime_host qjs32_shim; do
    gcc $CFLAGS -Itools/hosttest -c "tools/hosttest/$src.c" -o "build_host/i386/$src.o"
done
gcc -m32 -c tools/hosttest/qjs32_start.S -o build_host/i386/qjs32_start.o

SUPPORT="build/apps/browser_dom.o build/apps/browser_js.o \
build/apps/qjslibc/pico_libc.o"
for obj in build/apps/quickjs/*.o build/apps/qjslibc/math/*.o; do
    SUPPORT="$SUPPORT $obj"
done

link_and_run() {
    name=$1
    source=$2
    ld -m elf_i386 -static -e _start -o "build_host/$name" \
        build_host/i386/qjs32_start.o "build_host/i386/$source.o" \
        build_host/i386/qjs32_shim.o $SUPPORT \
        apps/qjslibc/runtime/libgcc-pico32.a
    "build_host/$name"
}

link_and_run browser_js32_host browser_js_host
link_and_run qjs32_runtime_host qjs32_runtime_host
printf '%s\n' 'ALL REPRODUCIBLE I386 CHECKS PASSED (28 + 121)'
