#!/bin/sh
# Round 6: the old 8-bit-palette harness below predates the true-colour
# renderer.  The media tests now live in r6_media_host (DASH, seek, SIMD,
# edit lists); set OLD_HARNESS=1 to try the old one anyway.
if [ -z "$OLD_HARNESS" ]; then
    sh "$(dirname "$0")/r6_media_host.sh" || exit 1
    D=${R6_CLIPS:-/var/tmp/dt}
    [ -f "$D/p360.mp4" ] && ./build_host/r6_media_host prog "$D/p360.mp4" | tail -3
    [ -f "$D/v720.mp4" ] && ./build_host/r6_media_host dash "$D/v720.mp4" 1078 "$D/a.mp4" 864 | tail -3
    exit 0
fi
# Rebuild and execute the actual freestanding i386 MP4/media objects.
# Only the Linux syscall start/shim and embedded test vector are host adapters.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build_host/i386 build_host
make PRO=1 build/apps/browser.pico

CFLAGS='-m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -w -Os -DPICO_FREESTANDING -DNDEBUG -DCONFIG_VERSION="2026-06-04" -Iapps -Iapps/qjslibc/include -Iapps/quickjs -Iapps/qjslibc/math -Iapps/minimp4 -Iapps/edge264 -Iapps/libxaac/common -Iapps/libxaac/decoder'

gcc $CFLAGS -Itools/hosttest -c tools/hosttest/qjs32_shim.c -o build_host/i386/qjs32_shim.o
gcc $CFLAGS -Itools/hosttest -c tools/media/i386_browser_media_host.c -o build_host/i386/i386_browser_media_host.o
gcc $CFLAGS -DPICO_MALLOC_TRACE -Itools/hosttest -c apps/qjslibc/pico_libc.c -o build_host/i386/pico_libc_trace.o
gcc -m32 -c tools/hosttest/qjs32_start.S -o build_host/i386/qjs32_start.o
gcc -m32 -c tools/media/i386_aac_blobs.S -o build_host/i386/i386_aac_blobs.o

SUPPORT='build/apps/browser_range.o build/apps/browser_dom.o build/apps/browser_js.o build_host/i386/pico_libc_trace.o build/apps/qjslibc/setjmp32.o build/apps/browser_media.o build/apps/media_aac.o build/apps/edge264/edge264.o build/apps/edge264/edge264_v3.o build/apps/browser_frag.o build/apps/browser_simd.o'
for obj in build/apps/libxaac/common/*.o build/apps/libxaac/decoder/*.o \
    build/apps/libxaac/decoder/drc_src/*.o build/apps/libxaac/decoder/generic/*.o \
    build/apps/libxaac/decoder/x86/*.o build/apps/quickjs/*.o build/apps/qjslibc/math/*.o; do
    SUPPORT="$SUPPORT $obj"
done

ld -m elf_i386 -static -e _start -o build_host/i386_browser_media_host \
    build_host/i386/qjs32_start.o build_host/i386/i386_browser_media_host.o \
    build_host/i386/qjs32_shim.o build_host/i386/i386_aac_blobs.o \
    $SUPPORT apps/qjslibc/runtime/libgcc-pico32.a

# Known YUV bars through the same real renderer, plus neutral-grey evidence.
gcc -O1 -w -ffunction-sections -fdata-sections \
    -Iapps -Iapps/minimp4 -Iapps/edge264 -Iapps/libxaac \
    -Wl,--gc-sections -o build_host/browser-color-render \
    tools/media/browser_color_render_host.c
./build_host/browser-color-render
exec build_host/i386_browser_media_host
