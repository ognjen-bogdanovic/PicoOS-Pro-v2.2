#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=${1:-store_content/photos.pico}
t=$(mktemp -d);trap 'rm -rf "$t"' EXIT
C='-m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -Wall -Wextra -Os -Iapps -Iapps/qjslibc/include'
gcc $C -c apps/crt0.c -o "$t/crt0.o"
gcc $C -c store_apps/photos.c -o "$t/photos.o"
gcc $C -c store_apps/photos_libc.c -o "$t/libc.o"
gcc $C -w -DBROWSER_IMAGE_SOURCE_PIXELS=12000000 -DBROWSER_IMAGE_INPUT_MAX=8388608 -c apps/browser_image.c -o "$t/image.o"
ld -m elf_i386 -T apps/app.ld -nostdlib --build-id=none --no-warn-rwx-segments -q -o "$t/photos.elf" "$t/crt0.o" "$t/photos.o" "$t/libc.o" "$t/image.o" apps/qjslibc/runtime/libgcc-pico32.a
objcopy -O binary "$t/photos.elf" "$t/photos.bin"
python3 tools/mkpico.py "$t/photos.elf" "$t/photos.bin" "$out" nm readelf
