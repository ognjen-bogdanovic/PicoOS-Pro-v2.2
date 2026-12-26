#!/bin/sh
# Builds and runs the desktop on the host with a fake screen, then writes
# PNG screenshots to tools/hosttest/out/.  No emulator needed.
set -e
cd "$(dirname "$0")/../.."
OUT=${PICO_HOST_OUT:-tools/hosttest/out}
mkdir -p "$OUT" build_host build_host/i386
MEM_CFLAGS='-m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -w -Os -Iinclude'
gcc $MEM_CFLAGS -c tools/hosttest/mem_host.c -o build_host/i386/mem_host.o
gcc -m32 -c tools/hosttest/qjs32_start.S -o build_host/i386/qjs32_start.o
ld -m elf_i386 -static -e _start -o build_host/mem_host build_host/i386/qjs32_start.o build_host/i386/mem_host.o
./build_host/mem_host
sed 's|#include "pico.h"|#include "hshim.h"|' kernel/wm.c > build_host/wm_host.c
gcc -O1 -w -Itools/hosttest -c build_host/wm_host.c -o build_host/wm_host.o
sed 's|#include "pico.h"|#include "hshim.h"|' kernel/font8x16.c > build_host/font_host.c
gcc -O1 -w -Itools/hosttest -c build_host/font_host.c -o build_host/font_host.o
gcc -O1 -w -Itools/hosttest -Iapps -o build_host/menu_host tools/hosttest/menu_host.c build_host/wm_host.o build_host/font_host.o
# Match the shipped i386/-Os code generation: a 64-bit or -O1-only host run
# missed the signed-normal-overflow hang that this regression now covers.
gcc -m32 -march=i386 -mtune=i386 -Os -g -w -Iapps -o build_host/gl3d_host tools/hosttest/gl3d_host.c
gcc -m32 -march=i386 -mtune=i386 -Os -g -w -Iapps -o build_host/drive_host tools/hosttest/drive_host.c
BROWSER_ENGINE="apps/browser_range.c apps/browser_dom.c apps/browser_js.c apps/browser_sites.c apps/browser_image.c apps/browser_color.c apps/browser_download.c apps/browser_viewer.c apps/quickjs/quickjs.c apps/quickjs/libregexp.c apps/quickjs/libunicode.c apps/quickjs/cutils.c apps/quickjs/dtoa.c tools/hosttest/browser_media_stubs.c"
BROWSER_FLAGS="-D_GNU_SOURCE -DCONFIG_VERSION=\"2026-06-04\" -Iapps/quickjs"
gcc -O1 -w -Itools/hosttest -Iapps $BROWSER_FLAGS -o build_host/browser_host tools/hosttest/browser_host.c build_host/font_host.o $BROWSER_ENGINE -lm -lpthread -latomic
gcc -O1 -w -Itools/hosttest -Iapps $BROWSER_FLAGS -DWIKIPEDIA_HOST_TEST -o build_host/wikipedia_host tools/hosttest/browser_host.c build_host/font_host.o $BROWSER_ENGINE -lm -lpthread -latomic
gcc -O1 -w -Iapps -o build_host/browser-natural-color tools/media/browser_natural_color_host.c apps/browser_color.c
./build_host/browser-natural-color
gcc -O1 -w -Iapps -o build_host/browser-color-lut tools/media/browser_color_host.c apps/browser_color.c
./build_host/browser-color-lut
gcc -O1 -w -ffunction-sections -fdata-sections -Iapps -Iapps/minimp4 -Iapps/edge264 -Iapps/libxaac \
    -Wl,--gc-sections -o build_host/browser-palette-parity tools/media/browser_palette_parity_host.c apps/browser_color.c
./build_host/browser-palette-parity
gcc -O1 -Wall -Wextra -o build_host/hda-digital tools/audio/hda_digital_host.c
./build_host/hda-digital
gcc -O1 -w -Iapps -o build_host/browser-download-viewer tools/hosttest/browser_download_viewer_host.c \
    apps/browser_download.c apps/browser_viewer.c apps/browser_image.c apps/browser_color.c
./build_host/browser-download-viewer
gcc -O1 -w -Itools/hosttest -Iapps $BROWSER_FLAGS -o build_host/sites_host tools/hosttest/sites_host.c apps/browser_sites.c apps/quickjs/quickjs.c apps/quickjs/libregexp.c apps/quickjs/libunicode.c apps/quickjs/cutils.c apps/quickjs/dtoa.c -lm -lpthread -latomic
gcc -O1 -Wall -Wextra -Iapps -o build_host/browser-range-fault tools/media/browser_range_fault_host.c apps/browser_range.c
gcc -O1 -Wall -Wextra -Iapps -o build_host/browser-range-async tools/media/browser_range_async_host.c apps/browser_range.c
gcc -O1 -Wall -Wextra -Iapps -o build_host/browser-range-parallel tools/media/browser_range_parallel_host.c apps/browser_range.c
gcc -O1 -Wall -Wextra -Iapps -o build_host/browser-image-host tools/hosttest/browser_image_host.c apps/browser_image.c -lm
./build_host/browser-range-fault
./build_host/browser-range-async
./build_host/browser-range-parallel
./build_host/browser-image-host
./build_host/sites_host
./build_host/gl3d_host
./build_host/drive_host
(cd "$OUT" && ../../../build_host/menu_host)
(cd "$OUT" && SCEN=net ../../../build_host/menu_host)
(cd "$OUT" && SCEN=netdns ../../../build_host/menu_host)
(cd "$OUT" && SCEN=netarp ../../../build_host/menu_host)
(cd "$OUT" && SCEN=wallpaper ../../../build_host/menu_host)
(cd "$OUT" && SCEN=longname ../../../build_host/menu_host)
(cd "$OUT" && SCEN=cursor ../../../build_host/menu_host)
(cd "$OUT" && SCEN=filesdrag ../../../build_host/menu_host)
(cd "$OUT" && SCEN=focusdrag ../../../build_host/menu_host)
(cd "$OUT" && SCEN=imageopen ../../../build_host/menu_host)
(cd "$OUT" && SCEN=audio ../../../build_host/menu_host)
(cd "$OUT" && SCEN=audiocompact ../../../build_host/menu_host)
(cd "$OUT" && SCEN=launchfail ../../../build_host/menu_host)
(cd "$OUT" && ../../../build_host/browser_host)
(cd "$OUT" && ../../../build_host/wikipedia_host)
for f in "$OUT"/*.ppm; do python3 tools/ppm2png.py "$f" "${f%.ppm}.png"; rm "$f"; done
ls "$OUT"
