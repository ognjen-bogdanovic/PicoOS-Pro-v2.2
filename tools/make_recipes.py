#!/usr/bin/env python3
from pathlib import Path
import json
rows=[]
for n,line in enumerate(Path('store_apps/assets/recipes-en.txt').read_text().splitlines(),1):
 parts=line.split('|')
 if len(parts)!=3 or not all(parts):raise ValueError(n)
 if not all(c.isascii() for c in line):raise ValueError((n,'non-ascii'))
 rows.append(parts)
assert len(rows)==100 and len({r[0].lower() for r in rows})==100
with Path('store_apps/assets/recipes-en.h').open('w') as f:
 f.write('/* Original concise recipes, for approximately two servings. */\nstatic const Recipe recipes[100]={\n')
 for row in rows:f.write('{'+','.join(json.dumps(s,ensure_ascii=True) for s in row)+'},\n')
 f.write('};\n')
