#!/usr/bin/env python3
"""Put a new kernel core into the shipped images - with no clang, xorriso or mtools.

    swap_kernel_core.py <release-dir> <kernel-core.bin> <out-dir> [boot.elf isohbr.elf]

<release-dir> holds PicoOS-Pro-2.2-BIOS.iso, -UEFI.iso and -USB-Quake.img as
shipped. The kernel core (everything below the PAPP app archive) is replaced
in each; the app archives, DOOM, Quake, persistence and every other byte are
left alone. Output sizes equal input sizes, so nothing in the ISO moves: the
two embedded images are overwritten in place, and the only other change is the
two sector-count words in the boot sector(s).

Every word it patches is first checked against what the shipped image says,
computed from the shipped kernel. If the offsets (from `nm` on boot.elf and
isohbr.elf, or the built-in defaults) were wrong, that check fails and nothing
is written.
"""
import os, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kernel_layout import archive_offset, SECTOR
from mkesp import build_esp

FLOPPY = 2949120
ESP_LBA, ESP_SECTORS = 10240, 16384


def words(elf, defaults):
    off = dict(defaults)
    if elf and os.path.exists(elf):
        for line in subprocess.run(['nm', elf], capture_output=True, text=True).stdout.splitlines():
            p = line.split()
            if len(p) == 3 and p[2] in off:
                off[p[2]] = int(p[0], 16) - 0x7C00
    return off['kernel_sectors'], off['kernel_only']


def w16(b, o): return struct.unpack_from('<H', b, o)[0]


# ---- FAT16 reader (any layout mkesp or mtools makes) ---------------------------
def fat_files(img):
    bps, spc, rsv, nfat, nroot, fsz = struct.unpack_from('<HBHBH', img, 11)[0], img[13], struct.unpack_from('<H', img, 14)[0], img[16], struct.unpack_from('<H', img, 17)[0], struct.unpack_from('<H', img, 22)[0]
    assert bps == 512
    fat = img[rsv * bps:(rsv + fsz) * bps]
    root = (rsv + nfat * fsz) * bps
    data = root + nroot * 32
    def chain(c):
        out = []
        while 2 <= c < 0xFFF8 and len(out) < 100000:
            out.append(c); c = struct.unpack_from('<H', fat, c * 2)[0]
        return out
    def clus(c): return img[data + (c - 2) * spc * bps: data + (c - 1) * spc * bps]
    def entries(raw):
        for i in range(0, len(raw), 32):
            e = raw[i:i + 32]
            if e[0] == 0: break
            if e[0] == 0xE5 or e[11] == 0x0F or e[11] & 0x08 or e[0] == 0x2E: continue   # deleted, LFN, volume label, . and ..
            nm = e[:8].decode('ascii').strip(); ex = e[8:11].decode('ascii').strip()
            yield (nm + ('.' + ex if ex else '')), e[11], struct.unpack_from('<H', e, 26)[0], struct.unpack_from('<I', e, 28)[0]
    files = {}
    def walk(raw, prefix):
        for name, attr, c, size in entries(raw):
            if attr & 0x10: walk(b''.join(clus(x) for x in chain(c)), prefix + name + '/')
            else: files[prefix + name] = b''.join(clus(x) for x in chain(c))[:size]
    walk(img[root:data], '')
    return files


def swap(blob, new_core):
    """new kernel + old app archive"""
    off = archive_offset(blob)
    assert off is not None, "no PAPP archive found"
    aligned = (len(new_core) + SECTOR - 1) // SECTOR * SECTOR
    out = new_core + b'\0' * (aligned - len(new_core)) + blob[off:]
    assert archive_offset(out) == aligned
    return out, off, aligned


def main():
    rel, core_p, outd = sys.argv[1:4]
    boot_elf = sys.argv[4] if len(sys.argv) > 4 else None
    iso_elf = sys.argv[5] if len(sys.argv) > 5 else None
    core = open(core_p, 'rb').read()
    if len(core) > 0x80000 - 0x10000: sys.exit("kernel core too big for the low-memory window")
    os.makedirs(outd, exist_ok=True)
    bk, bo = words(boot_elf, {'kernel_sectors': 0x1B4, 'kernel_only': 0x1B6})
    ik, io = words(iso_elf, {'kernel_sectors': 0x1AC, 'kernel_only': 0x1AE})

    # ---------------- ISOs ----------------
    for flavour in ('UEFI', 'BIOS'):
        p = f'{rel}/PicoOS-Pro-2.2-{flavour}.iso'
        iso = bytearray(open(p, 'rb').read())
        pvd = iso[16 * 2048:17 * 2048]
        root = struct.unpack_from('<I', pvd, 158)[0]
        rd = iso[root * 2048:root * 2048 + 2048]; ext = {}; q = 0
        while rd[q]:
            ext[bytes(rd[q + 33:q + 33 + rd[q + 32]]).decode().split(';')[0]] = (struct.unpack_from('<I', rd, q + 2)[0] * 2048, struct.unpack_from('<I', rd, q + 10)[0]); q += rd[q]
        # 1. the El Torito floppy image
        o, n = ext['PICOOS_P.IMG']
        img = bytearray(iso[o:o + n]); assert n == FLOPPY
        ks, kn = w16(img, bk), w16(img, bo)
        region = bytes(img[512:512 + ks * SECTOR])
        assert archive_offset(region) == kn * SECTOR, "floppy: boot sector words do not match its kernel (wrong offsets?)"
        new_region, old_off, aligned = swap(region, core)
        dk = aligned // SECTOR - kn
        struct.pack_into('<HH', img, bk, ks + dk, kn + dk)
        new_img = bytes(img[:512]) + new_region
        if len(new_img) > FLOPPY: sys.exit(f"{flavour}: floppy image would be {len(new_img)} bytes, limit {FLOPPY}")
        new_img += b'\0' * (FLOPPY - len(new_img))
        iso[o:o + n] = new_img
        # 2. the ESP image
        o2, n2 = ext['EFI.IMG']
        files = fat_files(bytes(iso[o2:o2 + n2]))
        kn_key = [k for k in files if k.upper() == 'PICOOS/KERNEL.BIN'][0]
        newk, _, _ = swap(files[kn_key], core)
        files[kn_key] = newk
        order = [(k, files[k]) for k in sorted(files, key=lambda k: (0 if k.upper().startswith('EFI') else 1, k))]
        esp = build_esp(n2 // SECTOR, order)
        assert len(esp) == n2
        iso[o2:o2 + n2] = esp
        # 3. the hybrid MBR in sector 0 of the ISO
        ok_, on_ = w16(iso, ik), w16(iso, io)
        assert on_ == kn, "ISO MBR kernel_only does not match the floppy image (wrong offsets?)"
        struct.pack_into('<HH', iso, ik, ok_ + dk, on_ + dk)
        open(f'{outd}/PicoOS-Pro-2.2-{flavour}.iso', 'wb').write(bytes(iso))
        print(f'{flavour} ISO: floppy kernel {ks}->{ks + dk} sectors, ESP kernel {len(files[kn_key])} bytes, MBR words patched')

    # ---------------- USB image ----------------
    usb = bytearray(open(f'{rel}/PicoOS-Pro-2.2-USB-Quake.img', 'rb').read())
    ks, kn = w16(usb, bk), w16(usb, bo)
    region = bytes(usb[512:512 + ks * SECTOR])
    assert archive_offset(region) == kn * SECTOR, "USB: boot sector words do not match its kernel (wrong offsets?)"
    new_region, _, aligned = swap(region, core)
    dk = aligned // SECTOR - kn
    if 1 + len(new_region) // SECTOR > ESP_LBA: sys.exit("USB: raw kernel would overlap the EFI partition")
    struct.pack_into('<HH', usb, bk, ks + dk, kn + dk)
    usb[512:ESP_LBA * SECTOR] = new_region + b'\0' * (ESP_LBA * SECTOR - 512 - len(new_region))
    esp_old = bytes(usb[ESP_LBA * SECTOR:(ESP_LBA + ESP_SECTORS) * SECTOR])
    files = fat_files(esp_old)
    kn_key = [k for k in files if k.upper() == 'PICOOS/KERNEL.BIN'][0]
    files[kn_key], _, _ = swap(files[kn_key], core)
    order = [(k, files[k]) for k in sorted(files, key=lambda k: (0 if k.upper().startswith('EFI') else 1, k))]
    esp = build_esp(ESP_SECTORS, order)
    assert len(esp) == ESP_SECTORS * SECTOR
    usb[ESP_LBA * SECTOR:(ESP_LBA + ESP_SECTORS) * SECTOR] = esp
    open(f'{outd}/PicoOS-Pro-2.2-USB-Quake.img', 'wb').write(bytes(usb))
    print(f'USB image: raw kernel {ks}->{ks + dk} sectors; ESP files: ' + ', '.join(sorted(files)))


if __name__ == '__main__':
    main()
