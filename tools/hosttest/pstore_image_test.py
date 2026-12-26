#!/usr/bin/env python3
"""Build a small hybrid image and verify its real persistence sectors."""
from pathlib import Path
import os
import struct
import subprocess
import tempfile
import zlib
import sys
import shutil

ROOT = Path(__file__).resolve().parents[2]


def main():
    with tempfile.TemporaryDirectory() as td:
        d = Path(td)
        image = d / "pico.img"
        if len(sys.argv) > 1:
            shutil.copyfile(Path(sys.argv[1]), image)
            raw = bytearray(image.read_bytes())
        else:
            boot = bytearray(512)
            boot[510:512] = b"\x55\xaa"
            (d / "boot.bin").write_bytes(boot)
            (d / "kernel.bin").write_bytes(bytes((i * 7) & 255 for i in range(1000)))
            (d / "BOOTX64.EFI").write_bytes(b"test-efi" * 20)
            env = dict(os.environ, PICO_ESP_SECTORS="16384", PICO_ESP_FAT="16",
                       PICO_PERSIST_SECTORS="131072")
            subprocess.run(["python3", str(ROOT / "tools/mkhybrid.py"),
                            str(d / "boot.bin"), str(d / "kernel.bin"),
                            str(d / "BOOTX64.EFI"), str(image)], env=env, check=True,
                           stdout=subprocess.DEVNULL)
            raw = bytearray(image.read_bytes())
            # A real boot.elf normally supplies these two fields through nm.
            struct.pack_into("<HH", raw, 436, 2, 2)
            image.write_bytes(raw)
        assert len(raw) == (26624 + 131072) * 512
        assert raw[462 + 4] == 0xA7, "reserved MBR partition missing"
        start = 26624 * 512
        header = raw[start:start + 512]
        assert header[:8] == b"PFSLOT1\0"
        version, generation, length, payload_crc = struct.unpack_from("<IIII", header, 8)
        assert (version, generation, length) == (1, 1, 8)
        assert struct.unpack_from("<I", header, 24)[0] == zlib.crc32(header[:24]) & 0xFFFFFFFF
        assert struct.unpack_from("<I", header, 28)[0] == 65536
        archive = raw[start + 512:start + 512 + length]
        assert archive == b"PFS1\0\0\0\0"
        assert zlib.crc32(archive) & 0xFFFFFFFF == payload_crc
        before = raw[start:]

        # The normal DOOM/app step must preserve every persistence byte.
        (d / "dummy.pico").write_bytes(b"PICO" + bytes(range(256)))
        subprocess.run(["python3", str(ROOT / "tools/addapp.py"), str(image),
                        "--esp-only", str(d / "dummy.pico")], check=True,
                       stdout=subprocess.DEVNULL)
        after = image.read_bytes()
        assert after[start:] == before, "adding an app changed the persistence area"
        print("PSTORE IMAGE/APPEND CHECKS PASSED (29 MB image, empty archive, MBR, CRC, append safety)")


if __name__ == "__main__":
    main()
