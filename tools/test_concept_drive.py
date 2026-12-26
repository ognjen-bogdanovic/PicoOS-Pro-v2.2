#!/usr/bin/env python3
"""Temporary public-link integration probe; no guest, no installation."""
import concurrent.futures,hashlib,urllib.request
from pathlib import Path
ids=dict(line.split() for line in Path('store_content/concept-drive-ids.tsv').read_text().splitlines())
def check(item):
 name,id=item;p=Path('store_content')/('previews' if name.endswith('.pss') else '')/name
 try:
  with urllib.request.urlopen('https://drive.google.com/uc?export=download&confirm=t&id='+id,timeout=35) as r: b=r.read(1048577)
  local=p.read_bytes();return name,len(b),hashlib.sha256(b).digest()==hashlib.sha256(local).digest(),''
 except Exception as e:return name,0,False,str(e)
with concurrent.futures.ThreadPoolExecutor(max_workers=6) as ex: r=list(ex.map(check,ids.items()))
for name,n,ok,err in r:
 if not ok:print('FAILED',name,n,err)
print('PASS',sum(ok for _,_,ok,_ in r),'/',len(r))
if not all(ok for _,_,ok,_ in r):raise SystemExit(1)
