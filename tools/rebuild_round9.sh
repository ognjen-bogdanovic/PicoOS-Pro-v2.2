#!/bin/sh
# Rebuild the round 9 images: the kernel core is reused from release-base/kernel-base.bin,
# the programs menu/files/browser are rebuilt from source and swapped in.
# needs: gcc -m32, clang, binutils, make, python3, mtools
set -e
SRC=$(cd "$(dirname "$0")/.." && pwd); T=$SRC/tools; B=$SRC/build; OUT=${1:-$SRC/../images}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
make -C "$SRC" -j4 PRO=1 build/boot.bin build/BOOTX64.EFI build/apps/menu.pico build/apps/files.pico build/apps/browser.pico
python3 $T/repack_apps.py $SRC/release-base/kernel-base.bin $OUT/kernel.bin $B/apps/menu.pico $B/apps/files.pico $B/apps/browser.pico
cd "$OUT"
python3 -c "import sys; sys.stdout.buffer.write(b'auto'+b' '*58+b'\r\n')" > display.txt
for pair in "PicoOS-Pro-2.2-BIOS.img 0" "PicoOS-Pro-2.2-UEFI-USB.img 131072"; do set -- $pair
  PICO_ESP_SECTORS=16384 PICO_ESP_FAT=16 PICO_PERSIST_SECTORS=$2 python3 $T/mkhybrid.py $B/boot.bin kernel.bin $B/BOOTX64.EFI $1 $B/boot.elf
  python3 $T/addapp.py $1 $SRC/TinyTownDeluxe.pki
  mcopy -o -i $1@@$((10240*512)) display.txt ::/PICOOS/DISPLAY.TXT
done
rm display.txt kernel.bin
