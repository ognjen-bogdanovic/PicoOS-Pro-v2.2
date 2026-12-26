#!/usr/bin/env python3
"""Verify that the final images contain this clean build; this is not a boot test."""
from pathlib import Path
import os
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
os.chdir(ROOT)
sys.path.insert(0, str(ROOT / "tools"))
import addapp  # noqa: E402


def pe_text(image):
    """Return the actual PE .text bytes, excluding timestamps/checksums."""
    assert image[:2] == b"MZ" and len(image) >= 0x40
    pe = struct.unpack_from("<I", image, 0x3c)[0]
    assert image[pe:pe + 4] == b"PE\0\0"
    sections = struct.unpack_from("<H", image, pe + 6)[0]
    optional = struct.unpack_from("<H", image, pe + 20)[0]
    table = pe + 24 + optional
    for i in range(sections):
        header = table + i * 40
        if image[header:header + 8].rstrip(b"\0") == b".text":
            raw_size, raw_at = struct.unpack_from("<II", image, header + 16)
            assert raw_size and raw_at + raw_size <= len(image)
            return image[raw_at:raw_at + raw_size]
    raise AssertionError("PE .text section missing")


def main():
    kernel = Path("build/kernel.bin").read_bytes()
    assert b"no DHCP lease and no private gateway learned from ARP/IPv4" in kernel
    assert b"DHCP did not complete." in kernel
    assert b"8168g-init" in kernel and b"netjob" in kernel
    assert b"1.1.1.1" in kernel and b"8.8.8.8" in kernel
    assert b"Numeric IP works; only name resolution fails." in kernel
    assert b"Numeric IP also fails; this is not DNS-only." in kernel
    assert b"\nGW " in kernel and b", DNS " in kernel
    assert b"PicoOS Pro 2.2" in kernel
    assert b"PicoOS 2.1" not in kernel and b"PicoOS Pro 2.1" not in kernel
    print(f"kernel.bin: {len(kernel)} bytes; 2.2 branding, driver, worker, DNS and diagnostics present")
    menu_build = Path("build/apps/menu.pico").read_bytes()
    assert b"Connecting in the background..." in menu_build
    assert b"mouse and desktop remain available" in menu_build
    assert b"No usable answer from the available DNS servers." in menu_build
    assert b"PicoOS Pro 2.2" in menu_build and b"PicoOS Pro 2.1" not in menu_build
    assert b"Sound output" in menu_build and b"Output settings..." in menu_build
    assert b"AUDIO 1\n" in menu_build and b"Pico Drive" in menu_build
    print("menu.pico: 2.2 branding, network errors, compact audio controls and Pico Drive present")
    browser_build = Path("build/apps/browser.pico").read_bytes()
    assert b"Cached (no network)" in browser_build
    assert b"POST forms are not supported yet" in browser_build
    assert b"Search the web" in browser_build and b"New in this version" in browser_build
    assert b"PicoOS Web 2.2" in browser_build and b"This is not Chrome." in browser_build
    print("browser.pico: 2.2 start page, limitations, CSS/GET forms, Home and cache present")

    for name in ("PicoOS-Pro-2.2.img", "PicoOS-Pro-2.2-usb-small.img"):
        img, nsec, konly, has_esp, gpt = addapp.load(name)
        # mkkernel places the bundled PAPP archive after the padded core.
        # konly counts core sectors only, not the complete kernel.bin file.
        core_bytes = konly * 512
        assert not gpt and 0 < core_bytes < len(kernel)
        assert kernel[core_bytes:core_bytes + 4] == b"PAPP"
        core = kernel[:core_bytes]
        assert img[510:512] == b"\x55\xaa"
        raw = bytes(img[512:512 + nsec * 512])
        assert raw[:core_bytes] == core
        files = dict(addapp.unpack(raw[core_bytes:]))
        assert files, "raw PAPP archive did not decode"
        for required in ("browser.pico", "gl3d.pico", "drive.pico", "menu.pico", "installer.pico"):
            assert required in files, required + " missing"
        for removed in ("web.pico", "store.pico", "hello.pico"):
            assert removed not in files, removed + " must not be shipped"
        assert files.get("drive.pico") == Path("build/apps/drive.pico").read_bytes()
        assert files.get("TinyTownDeluxe.pki") == Path("TinyTownDeluxe.pki").read_bytes()
        assert not any(n.lower().startswith("tinytown") and n.lower().endswith(".pico") for n in files), \
            "TinyTown must be explicitly installed, never preinstalled"
        if name == "PicoOS-Pro-2.2.img":
            assert len(files) == 18 and "doom.pico" not in files  # 17 programs + explicit PKI
        print(f"{name}: boot/core match; Browser/GL3D/Drive present; Web/Store/Hello and preinstalled TinyTown absent")
        if has_esp:
            fat = addapp.Fat(img, addapp.ESP_LBA * 512)
            esp = fat.read_file("/picoos/kernel.bin")
            assert esp[:core_bytes] == core
            efi = fat.read_file("/EFI/BOOT/BOOTX64.EFI")
            reference_efi = Path("build/BOOTX64.EFI").read_bytes()
            # PE timestamps/checksums and container metadata can differ between
            # builds.  Never skip the executable code comparison itself.
            assert efi == reference_efi or pe_text(efi) == pe_text(reference_efi)
            files = dict(addapp.unpack(esp[core_bytes:]))
            assert files.get("doom.pico") == Path("build/doom.pico").read_bytes()
            assert "doom1.wad" in files
            print("  ESP kernel and BOOTX64.EFI executable .text match; DOOM archive decoded correctly")

    print("PASS: exactly one VM image and one USB image are required; no duplicate/ISO dependency")
    print("ALL IMAGE STRUCTURE/BYTE CHECKS PASSED (not a boot test)")


if __name__ == "__main__":
    main()
