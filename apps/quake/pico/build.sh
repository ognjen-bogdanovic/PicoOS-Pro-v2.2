#!/bin/sh
# Development build. Does not install Quake into a PicoOS image.
set -eu
cd "$(dirname "$0")/../../.."
D=build/quake; mkdir -p "$D/engine" "$D/pico" "$D/math"
CFLAGS='-DPICOOS -m32 -march=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -Os -w -ffunction-sections -fdata-sections -Iapps/quake/libc -Iapps -Iapps/quake -Iapps/qjslibc/include -Iapps/qjslibc/math -Iapps/doom/libc -Iinclude'
FILES=$(sed -n '/^OBJS =/,/^$/p' apps/quake/makefile | grep -o '[a-z_]*$(OBJEXT)' | sed 's/$(OBJEXT)/.c/')
for src in $FILES; do clang $CFLAGS -c "apps/quake/$src" -o "$D/engine/${src%.c}.o"; done
for src in apps/quake/pico/*.c; do clang $CFLAGS -c "$src" -o "$D/pico/$(basename "${src%.c}").o"; done
clang -m32 -c apps/quake/pico/setjmp32.S -o "$D/pico/setjmp32.o"
clang $CFLAGS -c apps/crt0.c -o "$D/pico/crt0.o"
for src in apps/qjslibc/math/*.c; do [ "$(basename "$src")" = fabs.c ] && continue; clang $CFLAGS -c "$src" -o "$D/math/$(basename "${src%.c}").o"; done
ld -m elf_i386 -T apps/app.ld -nostdlib --emit-relocs --gc-sections -o "$D/quake.elf" "$D"/pico/*.o "$D"/engine/*.o "$D"/math/*.o apps/qjslibc/runtime/libgcc-pico32.a
objcopy -O binary "$D/quake.elf" "$D/quake.bin"
python3 tools/mkpico.py "$D/quake.elf" "$D/quake.bin" "$D/quake.pico" nm readelf
