#!/usr/bin/env python3
"""Create a signed PicoOS Store catalog using an offline Ed25519 PEM key.
Usage: python3 tools/store_sign.py catalog.txt private-key.pem output.pcat
Keep the private key secret; upload ONLY the signed output and app packages.
"""
import pathlib,subprocess,sys,tempfile
if len(sys.argv)!=4: raise SystemExit(__doc__)
text,key,out=map(pathlib.Path,sys.argv[1:]);data=text.read_bytes()
if len(data)>12000 or not data.startswith(b'PICO-STORE-1\n'):raise SystemExit('Bad or oversized catalogue')
with tempfile.TemporaryDirectory() as d:
 p=pathlib.Path(d);(p/'data').write_bytes(data)
 subprocess.run(['openssl','pkeyutl','-sign','-rawin','-inkey',str(key),'-in',str(p/'data'),'-out',str(p/'sig')],check=True)
 sig=(p/'sig').read_bytes()
 if len(sig)!=64:raise SystemExit('Unexpected Ed25519 signature length')
 out.write_bytes(b'PCAT1\n'+sig+data)
print(out, 'signed bytes',len(data))
