#!/bin/sh
# Build the round 6 media host test from the real freestanding objects.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build_host/i386
CFLAGS='-m32 -march=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -w -O2 -DPICO_FREESTANDING -DNDEBUG -Iapps -Iapps/qjslibc/include -Iapps/qjslibc/math -Iapps/minimp4 -Iapps/edge264'
gcc $CFLAGS -c tools/media/r6_media_host.c -o build_host/i386/r6_media_host.o
gcc -m32 -c tools/media/r6_start.S -o build_host/i386/r6_start.o
SUPPORT='build/apps/browser_media.o build/apps/browser_frag.o build/apps/browser_simd.o build/apps/media_aac.o build/apps/edge264/edge264.o build/apps/edge264/edge264_v3.o build/apps/qjslibc/pico_libc.o build/apps/qjslibc/setjmp32.o'
for obj in build/apps/libxaac/common/*.o build/apps/libxaac/decoder/*.o build/apps/libxaac/decoder/drc_src/*.o \
    build/apps/libxaac/decoder/generic/*.o build/apps/libxaac/decoder/x86/*.o build/apps/qjslibc/math/*.o; do
    SUPPORT="$SUPPORT $obj"
done
ld -m elf_i386 -static -e _start -o build_host/r6_media_host build_host/i386/r6_start.o \
    build_host/i386/r6_media_host.o $SUPPORT apps/qjslibc/runtime/libgcc-pico32.a
echo built build_host/r6_media_host
