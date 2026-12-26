#!/bin/sh
# Rebuild the shipped images exactly the way this release was produced.
#
# The desktop (apps/menu.pico), the browser (apps/browser.pico) and the UEFI
# loader (BOOTX64.EFI) are rebuilt from this source tree.
# Everything else - the kernel core, doom.pico and the Quake
# payload - is reused byte for byte from the previous release, because a
# full rebuild with a different GCC version produces different binaries.
# (A complete from-scratch build is still possible: make -j4 PRO=1 quake-image)
#
# usage: tools/build_release.sh <previous-release-dir> <output-dir>
#   previous-release-dir must contain kernel.bin and PicoOS-Pro-2.2-Quake-USB.img
# needs: gcc with -m32, clang, binutils, make, python3, mtools, xorriso
set -e
PREV=$(cd "$1" && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd)
SRC=$(cd "$(dirname "$0")/.." && pwd); T=$SRC/tools; B=$SRC/build
make -C "$SRC" PRO=1 build/boot.bin build/apps/menu.pico build/apps/browser.pico build/isohbr.elf build/BOOTX64.EFI
cd "$OUT"
python3 "$T/repack_apps.py" "$PREV/kernel.bin" kernel.bin "$B/apps/menu.pico" "$B/apps/browser.pico"

# DOOM from the ESP of the previous USB image (LBA 10240); the EFI loader is
# the freshly built one (it picks the screen's native resolution)
dd if="$PREV/PicoOS-Pro-2.2-Quake-USB.img" of=esp.img bs=512 skip=10240 count=16384 status=none
cp "$B/BOOTX64.EFI" BOOTX64.EFI
mcopy -o -i esp.img ::/PICOOS/KERNEL.BIN esp_kernel.bin
python3 - "$T" <<'PY'
import sys; sys.path.insert(0, sys.argv[1])
import addapp, kernel_layout
k = open('esp_kernel.bin', 'rb').read()
for name, data in addapp.unpack(k[kernel_layout.archive_offset(k):]):
    if name.lower() == 'doom.pico': open('doom.pico', 'wb').write(data)
PY

# small BIOS / VM image
python3 "$T/mkimage.py" "$B/boot.bin" kernel.bin PicoOS-Pro-2.2.img "$B/boot.elf"
python3 "$T/addapp.py" PicoOS-Pro-2.2.img "$SRC/TinyTownDeluxe.pki"

# hybrid BIOS/UEFI USB image with persistence, then the Quake payload
PICO_ESP_SECTORS=16384 PICO_ESP_FAT=16 PICO_PERSIST_SECTORS=32768 \
  python3 "$T/mkhybrid.py" "$B/boot.bin" kernel.bin BOOTX64.EFI u.img "$B/boot.elf"
python3 "$T/addapp.py" u.img "$SRC/TinyTownDeluxe.pki"
python3 "$T/addapp.py" u.img --esp-only doom.pico "$SRC/doom1.wad"
# \picoos\display.txt on the ESP: "auto" = the screen's native resolution;
# replace it with e.g. "1920x1080" from any PC to force a mode. It is padded
# to 64 bytes so PicoOS can rewrite it in place from Settings > Display.
python3 -c "import sys; sys.stdout.buffer.write(b'auto' + b' ' * 58 + b'\\r\\n')" > display.txt
touch -d '2026-09-21 12:00:00' display.txt
SOURCE_DATE_EPOCH=1789992000 mcopy -m -o -i u.img@@$((10240*512)) display.txt ::/PICOOS/DISPLAY.TXT
rm -f display.txt
mv u.img PicoOS-Pro-2.2-Quake-USB.img
tail -c +30408705 "$PREV/PicoOS-Pro-2.2-Quake-USB.img" >> PicoOS-Pro-2.2-Quake-USB.img

# ISO (same recipe as the Makefile, using this kernel)
objcopy -O binary "$B/isohbr.elf" isohbr.bin
python3 "$T/mkisombr.py" isohbr.bin "$B/isohbr.elf" kernel.bin PicoOS-Pro-2.2.img
python3 "$T/mkiso_kernel.py" kernel.bin kern_doom.bin doom.pico=doom.pico \
  doom1.wad="$SRC/doom1.wad" TinyTownDeluxe.pki="$SRC/TinyTownDeluxe.pki"
python3 "$T/mkesp.py" efi.img 16384 EFI/BOOT/BOOTX64.EFI=BOOTX64.EFI picoos/kernel.bin=kern_doom.bin
rm -rf iso && mkdir iso && cp PicoOS-Pro-2.2.img efi.img iso/
xorrisofs -quiet -o PicoOS-Pro-2.2.iso -V PICOOS -b PicoOS-Pro-2.2.img -c boot.cat \
  -eltorito-alt-boot -e efi.img -no-emul-boot -isohybrid-mbr isohbr.bin -isohybrid-gpt-basdat iso/
python3 "$T/mkisoesp.py" PicoOS-Pro-2.2.iso
rm -rf iso esp.img esp_kernel.bin efi.img kern_doom.bin isohbr.bin BOOTX64.EFI doom.pico
ls -l
