#!/bin/sh
# Build ONLY the kernel core (kernel-core.bin) with plain gcc + binutils,
# without building the apps (which need clang). Same flags as the Makefile.
# usage: tools/build_kernel_gcc.sh [outdir]   (default: build-core)
set -e
SRC=$(cd "$(dirname "$0")/.." && pwd); cd "$SRC"
OUT=${1:-build-core}; rm -rf "$OUT"; mkdir -p "$OUT"
CF="-m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector \
 -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc -Wall -Wextra -Os -Iinclude -DPICO_PRO"
printf '/* stub */\nvoid apps_install(void) { }\n' > "$OUT/apps_data.c"
for s in entry realboot vgaintr isr jmp switch smp_tramp; do gcc -m32 -c kernel/$s.S -o "$OUT/$s.o"; done
for f in kernel/*.c; do gcc $CF -c $f -o "$OUT/$(basename $f .c).o" & done; wait
NSRC=stubs/net_stub.c; [ -n "$(ls net/*.c 2>/dev/null)" ] && NSRC=$(ls net/*.c)
for f in $NSRC; do gcc $CF -c $f -o "$OUT/n_$(basename $f .c).o"; done
gcc $CF -c "$OUT/apps_data.c" -o "$OUT/apps_data.o"
OBJS="$OUT/entry.o $OUT/realboot.o $OUT/vgaintr.o $OUT/isr.o $OUT/jmp.o $OUT/switch.o $OUT/smp_tramp.o"
for o in $OUT/*.o; do case $o in */entry.o|*/realboot.o|*/vgaintr.o|*/isr.o|*/jmp.o|*/switch.o|*/smp_tramp.o) ;; *) OBJS="$OBJS $o";; esac; done
ld -m elf_i386 -T linker.ld -nostdlib --build-id=none -o "$OUT/kernel.elf" $OBJS
addr=$(nm "$OUT/kernel.elf" | awk '$3 == "real_boot" {print "0x" $1}')
[ "$addr" = "0x00010100" ] || { echo "real_boot at $addr, expected 0x00010100"; exit 1; }
objcopy -O binary --set-section-flags .bss=alloc,load,contents "$OUT/kernel.elf" "$OUT/kernel-core.bin"
echo "kernel core: $(stat -c%s "$OUT/kernel-core.bin") bytes (limit $((0x80000-0x10000)))"
