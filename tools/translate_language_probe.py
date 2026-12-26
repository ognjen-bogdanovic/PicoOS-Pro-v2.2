#!/usr/bin/env python3
"""Probe availability, not translation quality. Sends one public sample per language."""
import concurrent.futures,re,requests
from pathlib import Path
text=Path('store_apps/translate.c').read_text();languages=re.findall(r'\{"([^"]+)","([a-z-]+)"\}',text.split('#define LANGS')[0]);languages=[(n,c) for n,c in languages if c!='en']
def ask(item):
 n,c=item
 try:
  r=requests.get('https://clients5.google.com/translate_a/t',params={'client':'dict-chrome-ex','sl':'en','tl':c,'q':'Good morning'},timeout=20);j=r.json() if r.status_code==200 else [];v=j[0] if isinstance(j,list) and j and isinstance(j[0],str) else '';return n,c,r.status_code,v
 except Exception as e:return n,c,'error',str(e)[:100]
with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:out=list(pool.map(ask,languages))
for n,c,status,v in out:print(f'{c:5} {str(status):5} {n:18} {v}')
print('RECEIVED',sum(x[2]==200 and bool(x[3]) for x in out),'/',len(out),'nonempty responses; quality NOT evaluated')
