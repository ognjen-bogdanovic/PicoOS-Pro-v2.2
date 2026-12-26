#!/usr/bin/env python3
"""Replace only the Quake program in the previous PicoOS v2.2 USB release.
Tested on raw image files. USB block-device operation is Linux-only and has
not been tested on a physical device. Full-disk backup is essential.
"""
import argparse, hashlib, json, os, pathlib, stat, struct, subprocess, sys, zlib
BASE = 59392 * 512
OLD = '19feaf55671518257bd90460b2e3b4da705902c2bbe99a14fc97ec4315f7c69c'
NEW = '5e040fa273627b12ecacfe22633416fdec26863fa63f285db88faa41db11ae57'
PAK = '35a9c55e5e5a284a159ad2a62e0e8def23d829561fe2f54eb402dbc0a9a946af'
def die(message): raise SystemExit('STOPPED: ' + message)
def sha(data): return hashlib.sha256(data).hexdigest()
def readn(f, n):
    data = f.read(n)
    if len(data) != n: raise OSError('unexpected end of image/stick')
    return data
def writeall(f, data):
    # A short raw-device write must be treated as failure and rolled back.
    if f.write(data) != len(data): raise OSError('incomplete write')
def usb_check(path):
    if not sys.platform.startswith('linux'): die('--usb only works on Linux; elsewhere use the complete new image')
    try:
        result = subprocess.run(['lsblk','-J','-b','-o','NAME,PATH,TYPE,TRAN,SIZE,MOUNTPOINTS,MODEL,SERIAL',path],capture_output=True,text=True,check=True)
        d=json.loads(result.stdout)['blockdevices'][0]
    except Exception as e: die('cannot check the disk with lsblk: '+str(e))
    if d.get('type') != 'disk' or d.get('tran') != 'usb': die('target must be the WHOLE USB disk, not a partition or another disk')
    def walk(x):
        yield x
        for y in x.get('children',[]): yield from walk(y)
    for node in walk(d):
        if any(node.get('mountpoints') or []): die('unmount ALL partitions of the USB stick first')
    try:
        swaps=pathlib.Path('/proc/swaps').read_text().splitlines()[1:]
        paths={os.path.realpath(x.get('path','')) for x in walk(d)}
        if any(os.path.realpath(x.split()[0]) in paths for x in swaps): die('USB stick has active swap')
    except OSError as e: die('swap check failed: '+str(e))
    print('USB target:',d.get('path'), 'model:',d.get('model'), 'serial:',d.get('serial'), 'bytes:',d.get('size'))

def main():
    parser=argparse.ArgumentParser(description='Targeted Quake update; make a FULL backup of the stick FIRST.')
    group=parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--image', help='copy of a raw image to test with')
    group.add_argument('--usb', help='WHOLE unmounted USB disk on Linux, e.g. /dev/sdb')
    parser.add_argument('--backup', required=True, help='new backup file for the original Quake header and app, on a DIFFERENT disk')
    args=parser.parse_args();path=os.path.realpath(args.image or args.usb)
    st=os.stat(path)
    if args.image and not stat.S_ISREG(st.st_mode): die('--image only accepts regular files')
    if args.usb:
        if not stat.S_ISBLK(st.st_mode): die('--usb only accepts block devices')
        usb_check(path)
    backup=pathlib.Path(args.backup).expanduser()
    if backup.exists(): die('backup file already exists; choose a new name')
    new=pathlib.Path(__file__).with_name('quake-fixed.pico').read_bytes()
    if sha(new)!=NEW: die('update file has the wrong SHA-256')
    # Reading first never changes the device; verify all metadata and the complete PAK.
    with open(path,'rb',buffering=0) as f:
        f.seek(BASE);header=readn(f,512)
        magic,alen,plen,acrc,pcrc=struct.unpack_from('<8sIIII',header)
        if magic!=b'PICOQK1\0' or alen<=0 or alen>2*1024*1024 or plen!=18689235: die('not a supported previous Quake stick')
        sectors=(alen+511)//512
        if (len(new)+511)//512 != sectors: die('the new app does not fit in the same space')
        oldpad=readn(f,sectors*512);old=oldpad[:alen]
        if sha(old)==NEW: die('the update has already been applied')
        if sha(old)!=OLD or zlib.crc32(old)!=acrc: die('unknown or damaged old Quake app')
        pak=readn(f,plen)
        if sha(pak)!=PAK or zlib.crc32(pak)!=pcrc: die('Quake PAK differs or is damaged')
    print('Target:',path,'- old app and PAK verified.')
    print('ONLY the Quake header and app are changed; saved data is not deliberately overwritten.')
    print('Make a FULL backup first. A power failure or write error can cause damage.')
    if input('Type UPDATE to continue: ').strip()!='UPDATE': die('cancelled by the user; nothing written')
    try:
        with backup.open('xb') as b:
            b.write(header+oldpad);b.flush();os.fsync(b.fileno())
    except OSError as e: die('could not save the recovery copy; nothing written: '+str(e))
    newhdr=bytearray(header);struct.pack_into('<I',newhdr,8,len(new));struct.pack_into('<I',newhdr,16,zlib.crc32(new))
    newpad=new+b'\0'*(sectors*512-len(new))
    try:
        with open(path,'r+b',buffering=0) as f:
            f.seek(BASE);current=readn(f,512+sectors*512)
            if current!=header+oldpad: die('contents changed in the meantime; nothing written')
            f.seek(BASE+512);writeall(f,newpad);f.flush();os.fsync(f.fileno())
            f.seek(BASE);writeall(f,newhdr);f.flush();os.fsync(f.fileno())
            f.seek(BASE)
            if readn(f,512+sectors*512)!=bytes(newhdr)+newpad: raise OSError('read-back check failed')
        print('Done and read back. Recovery copy:',backup)
    except OSError as e:
        print('WRITE ERROR:',e,'Attempting recovery...')
        try:
            with open(path,'r+b',buffering=0) as f:
                f.seek(BASE+512);writeall(f,oldpad);f.flush();os.fsync(f.fileno())
                f.seek(BASE);writeall(f,header);f.flush();os.fsync(f.fileno())
                f.seek(BASE)
                if readn(f,512+sectors*512)!=header+oldpad: raise OSError('recovery check failed')
            print('The old Quake header and app have been restored.')
        except Exception as restore: print('RECOVERY FAILED:',restore,'Use your full backup; recovery copy:',backup)
        raise SystemExit(1)
if __name__=='__main__': main()
