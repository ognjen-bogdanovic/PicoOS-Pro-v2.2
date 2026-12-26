#!/usr/bin/env python3
"""Hand-assembled AML (what a BIOS compiler would produce) for the scanner test."""
import struct, sys
def pkg(body):
    n = len(body)
    if n + 1 < 0x40: return bytes([n + 1]) + body
    L = n + 2
    assert L < 0x1000
    return bytes([0x40 | (L & 0xF), L >> 4]) + body
def seg(s): return s.ljust(4, '_').encode()
def nm(path):
    root = path.startswith('\\'); parts = path.lstrip('\\').split('.')
    b = b'\\' if root else b''
    if len(parts) == 1: return b + seg(parts[0])
    if len(parts) == 2: return b + b'\x2e' + seg(parts[0]) + seg(parts[1])
    return b + b'\x2f' + bytes([len(parts)]) + b''.join(seg(p) for p in parts)
def i(v):
    if v == 0: return b'\x00'
    if v == 1: return b'\x01'
    if v < 256: return b'\x0a' + bytes([v])
    if v < 65536: return b'\x0b' + struct.pack('<H', v)
    return b'\x0c' + struct.pack('<I', v)
def s(x): return b'\x0d' + x.encode() + b'\0'
def eisa(x):
    m = [ord(c) - 0x40 for c in x[:3]]; h = int(x[3:], 16)
    b0 = (m[0] << 2) | (m[1] >> 3); b1 = ((m[1] & 7) << 5) | m[2]
    return b'\x0c' + bytes([b0, b1, h >> 8, h & 255])
def name(n, data): return b'\x08' + nm(n) + data
def scope(n, body): return b'\x10' + pkg(nm(n) + body)
def device(n, body): return b'\x5b\x82' + pkg(nm(n) + body)
def method(n, flags, body): return b'\x14' + pkg(nm(n) + bytes([flags]) + body)
def buf(data): return b'\x11' + pkg(i(len(data)) + data)
def package(items): return b'\x12' + pkg(bytes([len(items)]) + b''.join(items))
def i2c(addr, speed, src):
    sb = src.encode() + b'\0'
    td = struct.pack('<IH', speed, addr)
    body = bytes([1, 0, 1, 0]) + struct.pack('<H', 0) + bytes([1]) + struct.pack('<H', len(td)) + td + sb
    return b'\x8e' + struct.pack('<H', len(body)) + body
def mem32(base, ln): return b'\x86\x09\x00\x01' + struct.pack('<II', base, ln)
def gpioint(): return b'\x8c' + struct.pack('<H', 20) + bytes(20)
def rtemplate(*d): return buf(b''.join(d) + b'\x79\x00')
UUID = bytes.fromhex('F7F6DF3C67425545AD05B30A3D8938DE')
def dsm(reg):
    inner = (b'\xa0' + pkg(b'\x93\x6a' + i(2) + b'\x00' + b'\xa4' + buf(b'\x03')) +   # If(Arg2==0) Return(Buffer{3})
             b'\xa0' + pkg(b'\x93\x6a' + i(2) + b'\x01' + b'\xa4' + i(reg)))          # If(Arg2==1) Return(reg)
    return method('_DSM', 4, b'\xa0' + pkg(b'\x93\x68' + buf(UUID) + inner) + b'\xa4' + buf(b'\x00'))
def table(sig, body):
    hdr = sig.encode() + struct.pack('<IBB', 36 + len(body), 2, 0) + b'TEST  ' + b'TESTTBL ' + struct.pack('<III', 1, 0, 0)
    return hdr + body

dsdt = table('DSDT',
  name('\\_SB_.DBG0', i(5)) +                     # something in the root before the real content
  scope('\\_SB_', 
    device('PCI0', name('_HID', eisa('PNP0A08')) + name('_ADR', i(0)) +
      device('I2C1', name('_ADR', i(0x00150001)) +
         name('SSCN', package([i(0x1F4), i(0x258), i(0x1E)])) +
         name('FMCN', package([i(0x0101), i(0x01AA), i(0x28)])) ) +
      device('I2C0', name('_ADR', i(0x00150000))) +
      device('LPCB', name('_ADR', i(0x001F0000)) + method('FOO_', 0, b'\xa4\x00'))) +
    device('I2CA', name('_HID', s('AMDI0010')) + name('_UID', i(0)) +
      name('_CRS', rtemplate(mem32(0xFEDC2000, 0x1000), b'\x89\x06\x00\x09\x01' + struct.pack('<I', 10))) ) +
    device('I2CB', name('_HID', s('AMDI0010')) + name('_UID', i(1)) +
      name('_CRS', rtemplate(mem32(0xFEDC3000, 0x1000))))))

ssdt = table('SSDT',
  scope('\\_SB_.PCI0.I2C1',
    device('TPD0',
      name('_HID', s('ELAN0678')) + name('_CID', s('PNP0C50')) + name('_UID', i(1)) +
      name('SBFB', rtemplate(i2c(0x15, 400000, '\\_SB.PCI0.I2C1'))) +
      name('SBFG', rtemplate(gpioint())) +
      method('_CRS', 0, b'\xa4' + b'SBFB') + dsm(0x20) +
      method('_STA', 0, b'\xa4' + i(0x0f)))))

ssdt2 = table('SSDT',                                     # AMD laptop: touchpad as a child of the controller, CID as package, EISA _HID
  scope('\\_SB_', device('TPD1',
      name('_HID', eisa('PNP0C50')) +
      name('_CRS', rtemplate(i2c(0x2C, 400000, '\\_SB.I2CB'), gpioint())) +
      dsm(0x20))) +
  scope('\\_SB_', device('TPD2',
      name('_HID', s('SYNA2B4B')) + name('_CID', package([eisa('PNP0C50'), s('ACPI0C50')])) +
      method('_CRS', 0, rtemplate(i2c(0x2C, 100000, '\\_SB.I2CA')) and (b'\x08' + nm('LCL_') + rtemplate(i2c(0x2C, 100000, '\\_SB.I2CA')) + b'\xa4' + nm('LCL_')))))) 

for n, t in (('dsdt', dsdt), ('ssdt', ssdt), ('ssdt2', ssdt2)):
    open(n + '.bin', 'wb').write(t)
print('ok')
