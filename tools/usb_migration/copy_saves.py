#!/usr/bin/env python3
"""Copy verified PicoOS persistence from a disk-image BACKUP to a NEW image.

Never writes a source file or physical device; requires a nonexistent output
regular-file path. See README-MIGRATION.txt before use. No external packages.
"""
import argparse,os,shutil,stat,struct,sys,zlib
from pathlib import Path
LBA=26624; SLOT_SECTORS=65536; SECTOR=512
START=LBA*SECTOR; SLOT=SLOT_SECTORS*SECTOR; LENGTH=2*SLOT

def die(s):raise ValueError(s)
def crc(b):return zlib.crc32(b)&0xffffffff

def read_area(path):
 with path.open('rb') as f:
  if not stat.S_ISREG(os.fstat(f.fileno()).st_mode):die('Only normal disk-image files are accepted; devices are forbidden.')
  if os.fstat(f.fileno()).st_size<START+LENGTH:die('The image is too small for PicoOS persistent storage.')
  f.seek(510); signature=f.read(2)
  if signature!=b'\x55\xaa':die('No valid MBR signature; this is not a recognised PicoOS disk image.')
  f.seek(START);a=f.read(LENGTH)
  if len(a)!=LENGTH:die('Storage area could not be read completely.')
  return a

def parse_slot(slot):
 h=slot[:512]
 if h[:8]!=b'PFSLOT1\0':return None
 version,generation,ln,expected=struct.unpack_from('<4I',h,8)
 if version!=1 or ln<8 or ln>SLOT-512 or struct.unpack_from('<I',h,28)[0]!=SLOT_SECTORS or crc(h[:24])!=struct.unpack_from('<I',h,24)[0]:return None
 data=slot[512:512+ln]
 if crc(data)!=expected or data[:4]!=b'PFS1':return None
 count=struct.unpack_from('<I',data,4)[0]
 if count>128:return None
 at=8; files={}
 try:
  for _ in range(count):
   nl,flags,sz=struct.unpack_from('<HHI',data,at);at+=8
   if not 1<=nl<32 or at+nl+sz>len(data):return None
   name=data[at:at+nl].decode('ascii');at+=nl
   if '\0' in name or '/' in name or '\\' in name or name in files:return None
   files[name]=data[at:at+sz];at+=sz
 except (struct.error,UnicodeError):return None
 return (generation,files) if at==len(data) else None

def slots(area):return [x for x in (parse_slot(area[:SLOT]),parse_slot(area[SLOT:])) if x is not None]

def migrate(old,new,out):
 old=Path(old);new=Path(new);out=Path(out)
 source=read_area(old);source_slots=slots(source)
 if not source_slots:die('The backup has no valid PicoOS persistence slot. Original files remain untouched.')
 latest=max(source_slots,key=lambda x:x[0]);count=len(latest[1])
 # Old 2.2 releases used a 32-file limit. 64 allows safety room for all
 # preinstalled programs and transient downloads in the new 128-file kernel.
 if count>64:die('More than 64 persistent files; automatic migration is disabled to protect available file slots.')
 dest=read_area(new);target=slots(dest)
 if not target:die('The new image does not contain a valid empty PicoOS storage slot.')
 if any(entries for _,entries in target):die('The new image already has persistent files. Refusing to replace existing data.')
 flags=os.O_WRONLY|os.O_CREAT|os.O_EXCL
 if hasattr(os,'O_NOFOLLOW'):flags|=os.O_NOFOLLOW
 fd=os.open(out,flags,0o600)
 try:
  with os.fdopen(fd,'w+b') as target_file, new.open('rb') as inp:
   shutil.copyfileobj(inp,target_file,1024*1024)
   target_file.seek(START);target_file.write(source);target_file.flush();os.fsync(target_file.fileno())
  if read_area(out)!=source:die('Output verification failed.')
 except BaseException:
  try:out.unlink()
  except OSError:pass
  raise
 print(f'OK: {count} persisted files copied, generation {latest[0]}; output: {out}')
 print('Original image files were not modified. Flash only to a DIFFERENT, disposable USB stick.')

def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('old_backup');p.add_argument('new_image');p.add_argument('output');a=p.parse_args()
 try:migrate(a.old_backup,a.new_image,a.output)
 except (ValueError,OSError) as e:print('Migration refused:',e,file=sys.stderr);return 1
 return 0
if __name__=='__main__':sys.exit(main())
