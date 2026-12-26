#!/usr/bin/env python3
"""Minimal ISO9660 + El Torito writer (no xorriso needed).

    mkiso_simple.py out.iso LABEL floppy.img efi.img tree_dir [isohbr.bin]

Boot entries: BIOS = floppy.img (2.88 MB floppy emulation), UEFI = efi.img
(no emulation). This is a plain CD/DVD image for virtual machines and burning.
With the optional isohbr.bin the first sector becomes an isohybrid MBR (like
xorrisofs -isohybrid-mbr): the same file then also boots from a USB stick or hard
disk written with dd/Rufus, in BIOS (MBR code) and in UEFI (MBR type-0xEF partition).
"""
import os, struct, sys, datetime

SEC = 2048
out_p, label, floppy_p, efi_p, tree = sys.argv[1:6]
hbr_p = sys.argv[6] if len(sys.argv) > 6 else None

def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)
def pad(b, n, c=b' '): return (b + c * n)[:n]
def secs(n): return (n + SEC - 1) // SEC

now = datetime.datetime.utcnow()
def dt7(): return bytes([now.year - 1900, now.month, now.day, now.hour, now.minute, now.second, 0])
def dt17(): return now.strftime('%Y%m%d%H%M%S').encode() + b'00' + b'\0'

# ---- build the tree: entries are dicts {name, path|None, children|None, size}
def scan(path):
    items = []
    for n in sorted(os.listdir(path)):
        p = os.path.join(path, n)
        if os.path.isdir(p): items.append({'name': n.upper(), 'dir': True, 'kids': scan(p)})
        else: items.append({'name': n.upper(), 'dir': False, 'path': p, 'size': os.path.getsize(p)})
    return items
root = {'name': '', 'dir': True, 'kids': scan(tree)}
root['kids'].insert(0, {'name': 'PICOOS.IMG', 'dir': False, 'path': floppy_p, 'size': os.path.getsize(floppy_p)})

def rec_len(name, is_dir):
    nm = name if is_dir else name + ';1'
    l = 33 + len(nm); return l + (l & 1)
def dir_size(d):
    total, cur = 0, 0
    recs = [2 * (34)] + [0] + [rec_len(k['name'], k['dir']) for k in d['kids']]
    cur = 34 + 34
    for k in d['kids']:
        l = rec_len(k['name'], k['dir'])
        if (cur % SEC) + l > SEC: cur = (cur // SEC + 1) * SEC
        cur += l
    return secs(cur)

# ---- layout
lba = 16 + 3                         # PVD, boot record, terminator
pt_l, pt_m = lba, lba + 1; lba += 2  # path tables (one sector each)
dirs = []
def walk(d, parent):
    d['parent'] = parent; dirs.append(d)
    for k in d['kids']:
        if k['dir']: walk(k, d)
walk(root, None)
for d in dirs:
    d['lba'] = lba; d['secs'] = dir_size(d); lba += d['secs']
catalog_lba = lba; lba += 1
def place(d):
    global lba
    for k in d['kids']:
        if k['dir']: place(k)
        else: k['lba'] = lba; lba += secs(k['size']) if k['size'] else 1
place(root)
# make sure the boot images are findable
def find(d, name):
    for k in d['kids']:
        if not k['dir'] and k['name'] == name: return k
    for k in d['kids']:
        if k['dir']:
            r = find(k, name)
            if r: return r
floppy = find(root, 'PICOOS.IMG'); efi = find(root, os.path.basename(efi_p).upper())
total = lba

# ---- directory records
def record(name, is_dir, lba_, size, special=None):
    nm = special if special is not None else (name if is_dir else name + ';1')
    nmb = nm if isinstance(nm, bytes) else nm.encode()
    l = 33 + len(nmb); l += l & 1
    return (bytes([l, 0]) + both32(lba_) + both32(size) + dt7() +
            bytes([2 if is_dir else 0, 0, 0]) + both16(1) + bytes([len(nmb)]) + nmb).ljust(l, b'\0')
def dir_bytes(d):
    me = d; par = d['parent'] or d
    recs = [record('', True, me['lba'], me['secs'] * SEC, b'\0'), record('', True, par['lba'], par['secs'] * SEC, b'\1')]
    for k in d['kids']:
        recs.append(record(k['name'], k['dir'], k['lba'], k['secs'] * SEC if k['dir'] else k['size']))
    buf = b''
    for r in recs:
        if (len(buf) % SEC) + len(r) > SEC: buf += b'\0' * (SEC - len(buf) % SEC)
        buf += r
    return buf.ljust(d['secs'] * SEC, b'\0')

# ---- path tables
def path_table(big):
    order = []
    q = [root]
    while q:
        nxt = []
        for d in q:
            order.append(d)
            nxt += [k for k in d['kids'] if k['dir']]
        q = nxt
    idx = {id(d): i + 1 for i, d in enumerate(order)}
    b = b''
    for d in order:
        nm = d['name'].encode() or b'\0'
        par = idx[id(d['parent'])] if d['parent'] else 1
        e = bytes([len(nm) if d['name'] else 1, 0])
        e += struct.pack('>I' if big else '<I', d['lba']) + struct.pack('>H' if big else '<H', par) + nm
        if len(e) & 1: e += b'\0'
        b += e
    return b

ptl, ptm = path_table(False), path_table(True)

# ---- volume descriptors
def vd_pvd():
    rd = record('', True, root['lba'], root['secs'] * SEC, b'\0')[:34]
    v = bytes([1]) + b'CD001' + bytes([1, 0]) + pad(b'', 32) + pad(label.encode(), 32)
    v += b'\0' * 8 + both32(total) + b'\0' * 32 + both16(1) + both16(1) + both16(SEC)
    v += both32(len(ptl)) + struct.pack('<I', pt_l) + struct.pack('<I', 0) + struct.pack('>I', pt_m) + struct.pack('>I', 0)
    v += rd + pad(b'', 128) + pad(b'PICOOS', 128) + pad(b'', 128) + pad(b'', 128)
    v += pad(b'', 37) + pad(b'', 37) + pad(b'', 37)
    v += dt17() + dt17() + b'0' * 16 + b'\0' + dt17() + bytes([1, 0]) + b'\0' * 512 + b'\0' * 653
    return v.ljust(SEC, b'\0')
def vd_boot():
    v = bytes([0]) + b'CD001' + bytes([1]) + pad(b'EL TORITO SPECIFICATION', 32, b'\0') + b'\0' * 32
    v += struct.pack('<I', catalog_lba)
    return v.ljust(SEC, b'\0')
term = bytes([255]) + b'CD001' + bytes([1])
term = term.ljust(SEC, b'\0')

def catalog():
    val = bytearray(32)
    val[0] = 1; val[1] = 0; val[30] = 0x55; val[31] = 0xAA
    s = sum(struct.unpack('<16H', bytes(val))) & 0xFFFF
    struct.pack_into('<H', val, 28, (-s) & 0xFFFF)
    fsz = floppy['size']
    media = 3 if fsz > 1474560 + 1024 else 2          # 2.88 MB / 1.44 MB floppy
    d1 = bytes([0x88, media]) + struct.pack('<H', 0) + b'\0\0' + struct.pack('<H', 1) + struct.pack('<I', floppy['lba']) + b'\0' * 20
    hdr = bytes([0x91, 0xEF]) + struct.pack('<H', 1) + pad(b'UEFI', 28, b'\0')
    d2 = bytes([0x88, 0]) + struct.pack('<H', 0) + b'\0\0' + struct.pack('<H', min(efi['size'] // 512, 0xFFFF)) + struct.pack('<I', efi['lba']) + b'\0' * 20
    return (bytes(val) + d1 + hdr + d2).ljust(SEC, b'\0')

with open(out_p, 'wb') as f:
    f.write(b'\0' * (16 * SEC))
    f.write(vd_pvd()); f.write(vd_boot()); f.write(term)
    f.write(ptl.ljust(SEC, b'\0')); f.write(ptm.ljust(SEC, b'\0'))
    for d in dirs: f.write(dir_bytes(d))
    f.write(catalog())
    def emit(d):
        for k in d['kids']:
            if k['dir']: emit(k)
            else:
                assert f.tell() == k['lba'] * SEC, (k['name'], f.tell(), k['lba'] * SEC)
                data = open(k['path'], 'rb').read()
                f.write(data.ljust(max(secs(len(data)), 1) * SEC, b'\0'))
    emit(root)
    assert f.tell() == total * SEC
if hbr_p:
    mbr = bytearray(open(hbr_p, 'rb').read().ljust(512, b'\0'))
    def chs(l):
        spt, hd = 63, 255
        c, h, sct = l // (spt * hd), (l // spt) % hd, l % spt + 1
        if c > 1023: c, h, sct = 1023, 254, 63
        return bytes([h, ((c >> 2) & 0xC0) | sct, c & 0xFF])
    total512 = total * 4
    mbr[432:436] = struct.pack('<I', floppy['lba'] * 4)       # El Torito boot image, in 512-byte sectors
    mbr[436:440] = b'\0\0\0\0'
    mbr[440:444] = b'PIC1'                                    # disk signature (UEFI wants a non-zero one)
    mbr[444:446] = b'\0\0'
    # ONE partition: the EFI System Partition (efi.img), active. Overlapping MBR entries (an
    # "ISO partition" covering everything plus the ESP) make edk2/UEFI firmware throw the whole
    # table away, so the stick would not be found in UEFI. BIOS boots through the MBR code and
    # the patched LBA above and never looks at this table.
    e1 = bytes([0x80]) + chs(efi['lba'] * 4) + bytes([0xEF]) + chs(efi['lba'] * 4 + efi['size'] // 512 - 1) + struct.pack('<II', efi['lba'] * 4, efi['size'] // 512)
    mbr[446:462] = e1; mbr[462:510] = b'\0' * 48
    mbr[510:512] = b'\x55\xaa'
    with open(out_p, 'r+b') as f:
        f.write(mbr)
    print('  isohybrid MBR written (BIOS + UEFI USB boot)')
print(f'  {out_p}: {total * SEC // 1048576} MB, BIOS floppy @LBA {floppy["lba"]}, UEFI efi.img @LBA {efi["lba"]}')
