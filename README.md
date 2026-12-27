# PicoOS Pro v2.2 - My custom 32bit x86 OS written from scratch

PicoOS Pro v2.2 - My custom 32bit x86 OS written from scratch (Boots from USB and ISO, runs Doom AND Quake, custom formats, native USB 1.1/2.0/3.0, Ethernet + Wi-Fi on an Intel AX211, a browser that plays YouTube, and dynamic resolutions!)

Hi everyone! I'm building PicoOS completely from scratch (no Linux kernel, no external base) as a passion project to learn low-level development. PicoOS Pro v2.2 expands the system into a modern graphical desktop shell — with a web browser, an app Store, laptop touchpad support and real Wi-Fi — while keeping an extremely small footprint. The whole hybrid ISO is only about 12MB!

![PicoOS Pro v2.2 desktop](screenshots/picoos-v22-desktop.png)

Here is a quick overview of what is currently implemented:

- **Wi-Fi Support (NEW):** My own driver for the **Intel AX211** Wi-Fi chip (PCI 8086:54f0), including a WPA2-Personal supplicant written from scratch (`net/wifi_intel.c`, `net/wpa.c`). Join a network from the Network window ("Wi-Fi networks...") or the terminal (`wifi scan` / `wifi join <name>`). The Intel firmware blobs in `firmware/` are unmodified and ship with their licence.
- **Ethernet Support:** Wired networking on my own TCP/IP stack (`net/net.c`) with native drivers for **Intel e1000** (`net/e1000.c`) and **Realtek RTL8139 / RTL8168** (`net/rtl8139.c`, `net/rtl8168.c`) — the connection the browser, Store and YouTube tests run over in QEMU/VirtualBox, with Wi-Fi now available on laptops with an AX211. (A virtio-net driver source also lives in `drivers/`.)
- **Web Browser (NEW):** A Chrome-style browser with tabs, search, real JavaScript (QuickJS), images and website rendering — including a native YouTube view that actually plays videos with sound.
- **Native USB Stack:** Full native driver support for **USB 1.1, 2.0, and 3.0** (UHCI/OHCI, EHCI, and xHCI controllers), handling mice, keyboards and USB storage without relying on firmware emulation — even xHCI controllers above 4GB.
- **Graphics & Display (NEW):** Dynamic resolutions via the UEFI GOP framebuffer / VBE on BIOS, at the screen's native resolution. The framebuffer even works above 4GB through a PAE paging window, so modern laptops aren't stuck at 640x480.
- **Custom Desktop Environment (NEW):** A modern glass desktop with a Start-button launcher, floating dock and app grid, live widgets (clock, calendar, system monitor, network), smooth window animations, a real Task Manager, draggable desktop icons, Files/Calculator/Note/Draw/Terminal, and multiple user accounts with their own desktops.
- **Touchpad Support (NEW):** I2C-HID multitouch touchpads (Intel LPSS/DesignWare and AMD ACPI-MMIO) with a gesture engine in millimetres: tap-click, two-finger tap = right-click, two-finger scroll, palm rejection. Address and bus timing are read from ACPI.
- **App Store (NEW):** My own **.pki package format**. The Store catalog is signed and downloads are SHA-256 checked; installed apps/games get a desktop icon. The signing private key is deliberately **not** in this repository.
- **DOOM & Quake Ports:** `doomgeneric` ported as `doom.pico` — 320x200 software rendering, integer-scaled, the 4MB shareware WAD read in place from the disk image, only ~10MB of RAM needed (see `docs/DOOM.md`). Quake (shareware) runs too: arrows walk, Space jumps, Ctrl fires.
- **Custom Formats:** My own executable/package formats: `.pico` for programs, `.pki` for Store packages and `.dd` for automated scripts.
- **3D & Games:** A hand-written software 3D renderer (3D Studio, `apps/gl3d.c`), plus Snake, Tetris, Pong and more, and downloadable Store games.
- **Memory Efficiency:** An extremely low RAM footprint for a graphical OS with a browser (Doom: ~10MB). Everything is hand-written C and assembly — no Linux, no borrowed OS underneath.

## Screenshots

| | |
|---|---|
| ![Browser on PicoOS Pro v2.2](screenshots/picoos-v22-browser.png) | ![Network window, connected via Ethernet DHCP](screenshots/picoos-v22-network-connected.png) |
| ![Programs grid on PicoOS Pro v2.2](screenshots/picoos-v22-programs.png) | ![Terminal shell on PicoOS Pro v2.2](screenshots/picoos-v22-terminal.png) |

More in [`screenshots/`](screenshots/).

## Trying it

> ⚠️ Back up first: writing the `.img` erases the whole target drive. Use a spare USB stick. Turn Secure Boot off for UEFI boot.

Download from Releases (verify with `SHA256SUMS.txt`):

- `PicoOS-laptop-wifi.iso` / `.img` — laptops with an Intel AX211; join Wi-Fi via Network → "Wi-Fi networks..."
- `PicoOS-pc.iso` — wired-network variant
- `PicoOS-virtualbox.iso` — VirtualBox variant

## Building

Needs GCC with 32-bit support, clang, binutils, make, Python 3, mtools and xorriso:

```sh
sh tools/make_isos.sh ../isos     # 12MB hybrid BIOS/UEFI ISOs + USB image
make -j4 PRO=1 quake-image        # classic Pro/Quake images
```

## Limitations (the honest list)

- Wi-Fi: Intel AX211 only, WPA2-Personal/CCMP only, legacy rates (no 802.11n/ac/ax), no group key yet (router broadcasts aren't read), no auto-reconnect, password not saved.
- HTTPS certificates are **not** verified yet. I log into accounts on my own home network with it all the time while testing, but I wouldn't trust it with important passwords on public/untrusted networks yet. The login screen gives per-user desktops, but there is no filesystem encryption or permission model yet.
- Tested on real hardware (UEFI laptop: USB boot, I2C-HID touchpad with gestures, Intel AX211 Wi-Fi on a real WPA2 network, Ethernet) as well as in QEMU (BIOS + OVMF/UEFI). Please still use a spare USB stick when trying an image — writing an image erases the target drive!

## Repository layout

`kernel/` kernel & drivers · `net/` TCP/IP, NICs, AX211 Wi-Fi, WPA2, TLS · `drivers/` disk/audio/virtio · `apps/` desktop, browser, Store, games, DOOM/Quake · `boot/` + `efi/` BIOS/UEFI boot · `firmware/` Intel AX211 firmware · `tools/` build & image scripts · `tests/` host-side tests

## Licence

PicoOS is MIT-licensed (`LICENSE`, © 2026 the PicoOS authors). Third-party pieces keep their own licences: Intel Wi-Fi firmware (`firmware/LICENCE.iwlwifi_firmware`), the OpenBSD-derived Wi-Fi register layout (`NOTICE-wifi.txt`), DOOM/Quake shareware data, QuickJS and the media decoders in `apps/`.

*Side note: I am doing this as a passion project to learn low-level development. I am also currently researching and working on moving towards a 64-bit version next!*

I would love to hear your thoughts, feedback, or any advice on transitioning the kernel to 64-bit Long Mode!

**YouTube Channel for video demos:** [https://www.youtube.com/@picoOS-official](https://www.youtube.com/@picoOS-official)
**Google Drive Folder (Images & Source):** [https://drive.google.com/drive/folders/1IhkDtctSWyCxZxcDairacaYgRSwBojor?usp=drive_link](https://drive.google.com/drive/folders/1IhkDtctSWyCxZxcDairacaYgRSwBojor?usp=drive_link)
