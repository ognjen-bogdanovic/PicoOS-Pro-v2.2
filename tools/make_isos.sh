#!/bin/sh
# Build the three ISO images from this source tree.
#   sh tools/make_isos.sh <output-dir>
# needs: gcc -m32, clang, binutils, make, python3, mtools, xorriso
set -e
S=$(cd "$(dirname "$0")/.." && pwd); mkdir -p "$1"; OUT=$(cd "$1" && pwd)
T=$S/tools; B=$S/build; W=$(mktemp -d); cd "$S"
make PRO=1 build/boot.bin build/apps/menu.pico build/apps/browser.pico build/isohbr.elf build/BOOTX64.EFI >/dev/null
sh tools/build_kernel_gcc.sh "$W/core" >/dev/null
python3 "$T/mkkernel.py" "$W/core/kernel-core.bin" release-base/apps.papp "$W/k0.bin" >/dev/null
python3 "$T/repack_apps.py" "$W/k0.bin" "$W/kernel.bin" "$B/apps/menu.pico" "$B/apps/browser.pico"
cd "$W"
python3 "$T/mkiso_kernel.py" kernel.bin laptop.bin ax211.fw="$S/firmware/ax211.fw" \
    ax211.pnv="$S/firmware/ax211.pnv" TinyTownDeluxe.pki="$S/TinyTownDeluxe.pki" GoldFever.pki="$S/GoldFever.pki"
python3 "$T/mkiso_kernel.py" kernel.bin wired.bin TinyTownDeluxe.pki="$S/TinyTownDeluxe.pki" GoldFever.pki="$S/GoldFever.pki"

iso() {  # <name> <kernel for UEFI>
    python3 "$T/mkimage.py" "$B/boot.bin" kernel.bin PicoOS.img "$B/boot.elf" >/dev/null
    python3 "$T/addapp.py" PicoOS.img "$S/TinyTownDeluxe.pki" "$S/GoldFever.pki" >/dev/null
    objcopy -O binary "$B/isohbr.elf" isohbr.bin
    python3 "$T/mkisombr.py" isohbr.bin "$B/isohbr.elf" kernel.bin PicoOS.img >/dev/null
    python3 "$T/mkesp.py" efi.img 16384 EFI/BOOT/BOOTX64.EFI="$B/BOOTX64.EFI" picoos/kernel.bin="$2" >/dev/null
    rm -rf iso; mkdir iso; cp PicoOS.img efi.img iso/
    xorrisofs -quiet -o "$OUT/$1" -V PICOOS -b PicoOS.img -c boot.cat \
        -eltorito-alt-boot -e efi.img -no-emul-boot -isohybrid-mbr isohbr.bin -isohybrid-gpt-basdat iso/
    python3 "$T/mkisoesp.py" "$OUT/$1" >/dev/null
}
iso PicoOS-laptop-wifi.iso laptop.bin
iso PicoOS-pc.iso wired.bin
iso PicoOS-virtualbox.iso wired.bin
# laptop USB-stick image (same kernel and firmware as the laptop ISO)
PICO_ESP_SECTORS=16384 PICO_ESP_FAT=16 PICO_PERSIST_SECTORS=131072 \
    python3 "$T/mkhybrid.py" "$B/boot.bin" kernel.bin "$B/BOOTX64.EFI" usb.img "$B/boot.elf" >/dev/null
python3 "$T/addapp.py" usb.img "$S/TinyTownDeluxe.pki" "$S/GoldFever.pki" >/dev/null
python3 "$T/addapp.py" usb.img --esp-only "$S/firmware/ax211.fw" "$S/firmware/ax211.pnv" >/dev/null
python3 -c "import sys; sys.stdout.buffer.write(b'auto' + b' ' * 58 + b'\\r\\n')" > display.txt
mcopy -o -i usb.img@@$((10240*512)) display.txt ::/PICOOS/DISPLAY.TXT
cp usb.img "$OUT/PicoOS-laptop-wifi.img"
rm -rf "$W"
