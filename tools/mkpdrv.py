#!/usr/bin/env python3
"""Wrap a driver .pico into a signed PicoOS driver package (.pdrv).
Usage: mkpdrv.py out.pdrv in.pico private-key.pem id=.. name=.. ver=.. cat=.. match=..
Layout: "PDRV1\\n" + ed25519 signature(64) + meta(256, NUL padded) + .pico
The signature covers meta + .pico.  Without the key (a source build without
the store key) the signature is left as zeroes: the Driver Center refuses
such a package, the kernel's `drivers load` still accepts it for testing."""
import os, subprocess, sys, tempfile
if len(sys.argv) < 5: raise SystemExit(__doc__)
out, pico, key = sys.argv[1:4]
meta = "".join(a + "\n" for a in sys.argv[4:]).encode()
if len(meta) > 255: raise SystemExit("meta too long")
body = meta + b"\0" * (256 - len(meta)) + open(pico, "rb").read()
sig = b"\0" * 64
if os.path.exists(key):
    with tempfile.TemporaryDirectory() as d:
        open(d + "/b", "wb").write(body)
        subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key,
                        "-in", d + "/b", "-out", d + "/s"], check=True)
        sig = open(d + "/s", "rb").read()
    assert len(sig) == 64
else:
    print("  (no store key: unsigned test package)")
open(out, "wb").write(b"PDRV1\n" + sig + body)
print(f"  {out}: {len(body) + 70} bytes")
