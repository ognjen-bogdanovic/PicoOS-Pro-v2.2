#!/usr/bin/env python3
"""Build the signed PicoOS driver catalog (read by the Store's Drivers page).

  mkdrvcat.py drivers.list build/drivers out.pcat key.pem

drivers.list rows:  file|drive_id|description
The id, name, category and hardware match come from each .pdrv's own
metadata, so the catalog can never disagree with the driver it points at.
Output rows: id|name|cat|match|desc|size|drive_id|sha256
"""
import hashlib, os, subprocess, sys, tempfile

lst, ddir, out, key = sys.argv[1:5]
rows = ["PICO-DRIVERS-1"]
for line in open(lst):
    line = line.strip()
    if not line or line.startswith('#'): continue
    if line.startswith('@'):              # a pointer row, e.g. GPU -> Store app
        pid, name, cat, match, app, desc = line[1:].split('|', 5)
        rows.append('|'.join([pid, name, cat, match, desc, '0', 'app:' + app, '-']))
        continue
    f, did, desc = line.split('|', 2)
    b = open(os.path.join(ddir, f), 'rb').read()
    assert b[:6] == b'PDRV1\n'
    meta = b[70:326].split(b'\0')[0].decode()
    m = dict(kv.split('=', 1) for kv in meta.split('\n') if '=' in kv)
    rows.append('|'.join([m['id'], m['name'], m['cat'], m.get('match', ''), desc, str(len(b)), did, hashlib.sha256(b).hexdigest()]))
body = ('\n'.join(rows) + '\n').encode()
with tempfile.NamedTemporaryFile(delete=False) as t: t.write(body)
sig = subprocess.run(['openssl', 'pkeyutl', '-sign', '-inkey', key, '-rawin', '-in', t.name], capture_output=True, check=True).stdout
os.unlink(t.name)
assert len(sig) == 64
open(out, 'wb').write(b'PCAT1\n' + sig + body)
print(body.decode()); print(out, 6 + 64 + len(body), 'bytes')
