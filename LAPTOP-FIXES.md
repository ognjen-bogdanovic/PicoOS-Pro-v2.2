# PicoOS laptop fixes (touchpad, USB above 4 GB, Alder Lake-N) -- ported to round 6

Found and fixed on a real laptop (Intel Alder Lake-N, convertible with ELAN0647 touchpad on I2C-HID).
Everything is MIT licensed like the rest of PicoOS.

| Problem on the laptop | Fix | Where |
|---|---|---|
| No USB at all: both xHCI controllers sit above 4 GB, the 32-bit kernel could not reach them | PAE window that maps 64-bit MMIO into 32-bit space (`hmmio_map`) | `kernel/hmmio.c`, `kernel/xhci.c` |
| I2C controllers (Intel Serial IO) left with BAR0 = 0 by the firmware | The kernel places the BAR itself, tries up to 5 addresses, checks the DesignWare ID register (`pci_place_bar64`) | `kernel/pci.c`, `kernel/i2chid.c` |
| One USB "mouse" switched the PS/2 touchpad off; unplugging one pointer cancelled another | Pointer sources counted separately; PS/2 always probed on a laptop; laptop/desktop from the ACPI FADT (`machine_kind`) | `kernel/mouse.c`, `kernel/acpi.c`, `kernel/main.c` |
| ACPI reader gave up on the first thing it did not know (OperationRegion with a named offset, NoOp) | Reader resynchronises and keeps going; `AML_MAXDEV` 400 | `kernel/aml.c` |
| Silent failures | Reasons are now shown: shell commands `usb`, `touchpad`, `touchpad acpi`, `pci` | `kernel/usb.c`, `kernel/xhci.c`, `kernel/shell.c` |
| Pointer too big on full-HD screens | 1.5x instead of 2x (`CURSOR_BIG_HALVES`) | `apps/menu.c` |

## Testing without hardware
    sh tests/touchpad_host/run.sh          # gcc + python3 only, runs under AddressSanitizer
For booting: build the kernel core (`sh tools/build_kernel_gcc.sh`), put it in an image with
`tools/swap_kernel_core.py`, and boot it with QEMU + OVMF (`-machine q35`, `-device qemu-xhci`: OVMF puts that
controller above 4 GB, exactly like the laptop). The menu app can be swapped with `tools/repack_menu.py`.

## Honest limits
Only tested on one laptop model and in QEMU. The BAR placement is an informed guess that is verified at run time
(the log in `touchpad` shows every address tried). Touchpad is polled at 50 Hz: no GPIO interrupt.

## Round 6 specifics
* `kernel/wc.c` (write-combined framebuffer) used its own non-PAE 4 MB page directory. That cannot reach
  device registers above 4 GB, so `wc.c` now uses the PAE tables that `kernel/hmmio.c` builds
  (`hmmio_tables()`, `hmmio_wc_range()`): the same identity map, the same PAT entry 4 = write-combining
  for the framebuffer, plus room for the windows onto 64-bit device registers. The SMP trampoline copies
  CR3/CR4, so the other cores pick the PAE tables up.
* `xhci.c`: the window comes first; round 6's "move the BAR below 4 GB" (`pci_bar_move_low`) is kept as the
  fallback for CPUs without PAE.
* `tools/build_kernel_gcc.sh` now also assembles `smp_tramp.S` (round 6 added it to the Makefile only).
* Checked in QEMU + OVMF (`-smp 4`, two xHCI controllers above 4 GB): 4 cores, write-combining on, USB mouse
  and keyboard work. Only the shipped hardware (one Alder Lake-N laptop) was used for the real-world test,
  and that was before the port to round 6.

## Aurora: the new desktop look (apps/aurora.h, apps/menu.c)
* **Drawing:** true-colour, anti-aliased rounded shapes, gradients, soft shadows, and *frosted glass* (the
  wallpaper is blurred at a quarter of the resolution once, then panels tint and show that haze). No floating point.
* **Icons:** 20+ icons drawn from shapes at any size (squircle tile, gloss, white glyph, soft shadow), no bitmaps:
  This PC, Files, USB, Terminal, Programs, Network, Browser, Store, Settings, Calculator, Notes, Draw, Drive,
  3D, Make, Info, Games (each its own colour), Task manager, Code, Photo, Clock, Warning, User. Programs
  without a glyph get a coloured letter tile. Products (Doom, Quake) keep their own pictures.
* **Dock instead of taskbar:** a floating glass pill in the middle: Start, Search, four pinned programs
  (Files, Browser, Terminal, Store), then the open windows as icons with an activity dot. Status pill on the
  right: volume, network, USB mouse, clock. `TB_H` is 68 (the strip the dock lives in); the wallpaper now
  runs to the bottom edge.
* **Start panel:** a centred glass sheet with a search pill and a grid of program icons (3-6 columns by width),
  it grows and shrinks with the number of programs, arrow keys move in two dimensions.
* **Windows:** radius 12, soft shadow, program icon in the title bar, smooth minimise / maximise / close.
* **Pop-ups:** the right-click menu, the volume panel (with a round-knob slider) and the power menu are glass.
All hit testing is unchanged in behaviour: the same hover ids, the geometry lives in `dock_*()`, `tray_*()`, `sm_*()`.
