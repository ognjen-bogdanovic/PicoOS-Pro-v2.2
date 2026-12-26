#!/bin/sh
# Real freestanding i386 media objects plus Linux syscall/test-clock adapters.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build_host/i386 build_host
make PRO=1 build/apps/browser.pico
CFLAGS='-m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -w -Os -DPICO_FREESTANDING -DNDEBUG -DCONFIG_VERSION="2026-06-04" -Iapps -Iapps/qjslibc/include -Iapps/quickjs -Iapps/qjslibc/math -Iapps/minimp4 -Iapps/edge264 -Iapps/libxaac/common -Iapps/libxaac/decoder'
OUT=build_host/i386_browser_long_av_host
OBJ=build_host/i386/i386_browser_long_av_host.o
if [ "${LONG_AV_SLOW:-0}" = 1 ]; then
    CFLAGS="$CFLAGS -DLONG_AV_SLOW"
    OUT=build_host/i386_browser_long_av_slow_host
    OBJ=build_host/i386/i386_browser_long_av_slow_host.o
fi
gcc $CFLAGS -Itools/hosttest -c tools/hosttest/qjs32_shim.c -o build_host/i386/qjs32_shim.o
gcc $CFLAGS -Itools/hosttest -c tools/media/i386_browser_long_av_host.c -o "$OBJ"
gcc $CFLAGS -DPICO_MALLOC_TRACE -Itools/hosttest -c apps/qjslibc/pico_libc.c -o build_host/i386/pico_libc_trace.o
gcc -m32 -c tools/hosttest/qjs32_start.S -o build_host/i386/qjs32_start.o
gcc -m32 -c tools/media/i386_long_av_blobs.S -o build_host/i386/i386_long_av_blobs.o
SUPPORT='build/apps/browser_range.o build/apps/browser_dom.o build/apps/browser_js.o build_host/i386/pico_libc_trace.o build/apps/qjslibc/setjmp32.o build/apps/browser_media.o build/apps/media_aac.o build/apps/edge264/edge264.o'
for obj in build/apps/libxaac/common/*.o build/apps/libxaac/decoder/*.o \
    build/apps/libxaac/decoder/drc_src/*.o build/apps/libxaac/decoder/generic/*.o \
    build/apps/libxaac/decoder/x86/*.o build/apps/quickjs/*.o build/apps/qjslibc/math/*.o; do
    SUPPORT="$SUPPORT $obj"
done
ld -m elf_i386 -static -e _start -o "$OUT" \
    build_host/i386/qjs32_start.o "$OBJ" \
    build_host/i386/qjs32_shim.o build_host/i386/i386_long_av_blobs.o \
    $SUPPORT apps/qjslibc/runtime/libgcc-pico32.a
exec "$OUT"
