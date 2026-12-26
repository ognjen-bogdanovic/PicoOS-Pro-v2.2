# PicoOS build
CC      := gcc
LD      := ld
# `make PRO=1` builds PicoOS Pro v2.2: every program on the disk (stars and
# pong included), the modern Menu desktop, and user-facing PicoOS image names.
PROCFLAGS := $(if $(PRO),-DPICO_PRO,)
# The Pro build has a release name matching the visible PicoOS version.
IMG       := $(if $(PRO),PicoOS-Pro-2.2,PicoOS-2.2)

DEPFLAGS := -MMD -MP
CFLAGS  := -m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie -fno-stack-protector \
           -fno-asynchronous-unwind-tables -fno-builtin -nostdlib -nostdinc \
           -Wall -Wextra -Os -Iinclude $(PROCFLAGS) $(DEPFLAGS)
ASFLAGS := -m32 -c
LDFLAGS := -m elf_i386 -T linker.ld -nostdlib --build-id=none

BUILD   := build
CSRC    := $(wildcard kernel/*.c)
NSRC    := $(if $(wildcard net/*.c),$(wildcard net/*.c),stubs/net_stub.c)
OBJ     := $(BUILD)/entry.o $(BUILD)/realboot.o $(BUILD)/vgaintr.o $(BUILD)/isr.o $(BUILD)/jmp.o $(BUILD)/switch.o $(BUILD)/smp_tramp.o \
           $(patsubst kernel/%.c,$(BUILD)/%.o,$(CSRC)) \
           $(patsubst %.c,$(BUILD)/%.o,$(NSRC)) \
           $(BUILD)/apps_data.o

# ---- .pico programs --------------------------------------------------
# Built with the same 386 flags as the kernel, but linked flat at 0x30000
# against apps/picoapp.h instead of the kernel headers. They end up baked
# into the kernel image as ramdisk files.
# The graphical desktop is a normal .pico program, bundled into the store
# and started by kernel/main.c. Keep every useful app in the daily-use image;
# Old desktop variants, the crash demo and the superseded Web/Store/Hello
# programs stay out.  Browser is the single retained web application; gl3d
# is the visible, honestly labelled software-3D application.
APP_SRC   := $(filter-out apps/crt0.c apps/desk.c apps/gdesk.c apps/win95.c apps/crash.c \
               apps/web.c apps/hello.c apps/store_sha256.c \
               apps/browser_dom.c apps/browser_js.c apps/browser_sites.c apps/browser_range.c \
               apps/browser_image.c apps/browser_color.c apps/browser_download.c apps/browser_viewer.c \
               apps/browser_media.c apps/browser_frag.c apps/browser_simd.c apps/media_aac.c apps/menu_photo.c,$(wildcard apps/*.c))
APP_NAMES := $(patsubst apps/%.c,%,$(APP_SRC))
APP_PICO  := $(patsubst %,$(BUILD)/apps/%.pico,$(APP_NAMES))
APP_CFLAGS := -m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie \
              -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
              -nostdlib -nostdinc -Wall -Wextra -Os -Iapps $(PROCFLAGS) $(DEPFLAGS)
# NOLOGIN=1: the desktop starts without the login screen (accounts stay available inside)
ifeq ($(NOLOGIN),1)
APP_CFLAGS += -DPICO_NO_LOGIN
endif

# The browser carries the real QuickJS VM, its DOM and a small offline C/math
# runtime.  These are support objects, not standalone .pico applications.
BROWSER_CFLAGS := $(APP_CFLAGS) -DPICO_FREESTANDING -DNDEBUG \
                  -DCONFIG_VERSION=\"2026-06-04\" -Iapps/qjslibc/include \
                  -Iapps/quickjs -Iapps/qjslibc/math
QJS_CFLAGS     := $(BROWSER_CFLAGS) -w
QJS_SRC        := apps/quickjs/quickjs.c apps/quickjs/libregexp.c \
                  apps/quickjs/libunicode.c apps/quickjs/cutils.c apps/quickjs/dtoa.c
LIBM_SRC       := $(wildcard apps/qjslibc/math/*.c)
MEDIA_CFLAGS   := $(BROWSER_CFLAGS) -w -mno-sse -mno-sse2 -mno-mmx \
                  -Iapps/minimp4 -Iapps/edge264 -Iapps/libxaac/common \
                  -Iapps/libxaac/decoder -Iapps/libxaac/decoder/drc_src
XAAC_SRC       := $(wildcard apps/libxaac/common/*.c) $(wildcard apps/libxaac/decoder/*.c) \
                  $(wildcard apps/libxaac/decoder/drc_src/*.c) \
                  $(wildcard apps/libxaac/decoder/generic/*.c) $(wildcard apps/libxaac/decoder/x86/*.c)
BROWSER_OBJ    := $(BUILD)/apps/browser.o $(BUILD)/apps/browser_range.o $(BUILD)/apps/browser_dom.o \
                  $(BUILD)/apps/browser_js.o $(BUILD)/apps/browser_sites.o $(BUILD)/apps/browser_image.o \
                  $(BUILD)/apps/browser_color.o $(BUILD)/apps/browser_download.o \
                  $(BUILD)/apps/browser_viewer.o \
                  $(BUILD)/apps/qjslibc/pico_libc.o \
                  $(BUILD)/apps/qjslibc/setjmp32.o $(BUILD)/apps/qjslibc/popcount_shim.o $(BUILD)/apps/browser_media.o $(BUILD)/apps/media_aac.o \
                  $(BUILD)/apps/browser_frag.o $(BUILD)/apps/browser_simd.o \
                  $(BUILD)/apps/edge264/edge264.o $(BUILD)/apps/edge264/edge264_v3.o \
                  $(patsubst apps/%.c,$(BUILD)/apps/%.o,$(XAAC_SRC)) \
                  $(patsubst apps/%.c,$(BUILD)/apps/%.o,$(QJS_SRC)) \
                  $(patsubst apps/%.c,$(BUILD)/apps/%.o,$(LIBM_SRC))
PICO_LIBGCC    := apps/qjslibc/runtime/libgcc-pico32.a

# The UEFI loader needs no gnu-efi: efi/uefi.h declares the firmware
# interface itself, and the whole loader runs in the firmware's calling
# convention (-mabi=ms), so calls need no wrappers either.
EFI_CFLAGS := -Iefi -fpic -ffreestanding -fno-stack-protector -fno-strict-aliasing \
              -fno-asynchronous-unwind-tables -fno-ident \
              -fshort-wchar -mno-red-zone -mabi=ms -Wall

.PHONY: all apps clean

# The names are the documentation. Somebody wrote the UEFI-only image to a USB
# stick, booted a BIOS machine with it, got a blinking cursor and reasonably
# concluded the OS was broken -- that image is GPT with an EFI partition and
# nothing for a BIOS to start. The one to write to a stick is now called
# exactly that, and the special case is off in extra/.
# Two files to ship: a stick/hard-disk image and a CD. The 64 MiB FAT32
# variants (picoos-usb.img, extra/*-uefi-only.img) still build on request,
# they are just not made by default.
# The delivery has one VM image and one USB image.  ISO/duplicate-name targets
# remain available explicitly for developers, but are not release defaults.
all: $(IMG)-usb-small.img $(IMG).img

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/%.o: kernel/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/net:
	@mkdir -p $(BUILD)/net

$(BUILD)/net/%.o: net/%.c | $(BUILD)/net
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/stubs:
	@mkdir -p $(BUILD)/stubs

$(BUILD)/stubs/%.o: stubs/%.c | $(BUILD)/stubs
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.S | $(BUILD)
	$(CC) $(ASFLAGS) $< -o $@

.PRECIOUS: $(BUILD)/apps/%.o $(BUILD)/apps/%.elf $(BUILD)/apps/%.bin

$(BUILD)/apps/quickjs $(BUILD)/apps/qjslibc $(BUILD)/apps/qjslibc/math:
	@mkdir -p $@

$(BUILD)/apps/quickjs/%.o: apps/quickjs/%.c | $(BUILD)/apps/quickjs
	$(CC) $(QJS_CFLAGS) -c $< -o $@

$(BUILD)/apps/qjslibc/math/%.o: apps/qjslibc/math/%.c | $(BUILD)/apps/qjslibc/math
	$(CC) $(QJS_CFLAGS) -c $< -o $@

$(BUILD)/apps/qjslibc/pico_libc.o: apps/qjslibc/pico_libc.c | $(BUILD)/apps/qjslibc
	$(CC) $(BROWSER_CFLAGS) -c $< -o $@

$(BUILD)/apps/qjslibc/setjmp32.o: apps/qjslibc/setjmp32.S | $(BUILD)/apps/qjslibc
	$(CC) -m32 -c $< -o $@

$(BUILD)/apps/browser.o $(BUILD)/apps/browser_range.o $(BUILD)/apps/browser_dom.o $(BUILD)/apps/browser_js.o $(BUILD)/apps/browser_sites.o $(BUILD)/apps/browser_color.o $(BUILD)/apps/browser_download.o $(BUILD)/apps/browser_viewer.o: $(BUILD)/apps/%.o: apps/%.c apps/picoapp.h | $(BUILD)/apps
	$(CC) $(BROWSER_CFLAGS) -c $< -o $@

$(BUILD)/apps/browser_media.o $(BUILD)/apps/media_aac.o $(BUILD)/apps/browser_frag.o: $(BUILD)/apps/%.o: apps/%.c apps/picoapp.h apps/browser_frag.h apps/browser_media.h
	@mkdir -p $(dir $@)
	$(CC) $(MEDIA_CFLAGS) -O2 -c $< -o $@

# stb_image uses the Browser's freestanding libc headers, not the bare-app
# subset. Keep this explicit so a clean -nostdinc target build cannot pick
# the generic app rule and fail only after host tests have passed.
$(BUILD)/apps/browser_image.o: apps/browser_image.c apps/browser_image.h apps/stb_image.h apps/picoapp.h
	@mkdir -p $(dir $@)
	$(CC) $(BROWSER_CFLAGS) -c $< -o $@

$(BUILD)/apps/libxaac/%.o: apps/libxaac/%.c
	@mkdir -p $(dir $@)
	$(CC) $(MEDIA_CFLAGS) -c $< -o $@

# edge264 is an amalgamated translation unit (VARIANT undefined = the public
# API plus one decoder build).  Round 6: the decoder is built for SSE2 (any
# Pentium 4 / Athlon 64 or newer) with a second SSE4.2 + POPCNT build chosen
# at run time by CPUID (pico_cpu.h).  Measured on a 640x360 clip: the old
# no-SIMD build 88 fps, SSE2 ~1000 fps, SSE4.2 ~1400 fps.  The kernel saves
# SSE state per task (task.c, fxsave/xsave); -mstack-alignment=4 makes clang
# realign the stack because PicoOS app stacks are only 4-byte aligned.  On a
# CPU without SSE2 the Browser still runs; only video playback says why not.
EDGE264_SIMD := $(filter-out -mno-sse -mno-sse2 -mno-mmx -Os,$(MEDIA_CFLAGS)) -O2 -march=i686 \
                -mstack-alignment=4 -isystem $(shell clang -print-resource-dir)/include \
                -Iapps/edge264/src -include apps/edge264/pico_platform.h
$(BUILD)/apps/edge264/edge264.o: apps/edge264/src/edge264.c apps/edge264/pico_platform.h apps/pico_cpu.h
	@mkdir -p $(dir $@)
	clang $(EDGE264_SIMD) -msse -msse2 -DHAS_X86_64_V3 -c $< -o $@
$(BUILD)/apps/browser_simd.o: apps/browser_simd.c apps/browser_simd.h
	@mkdir -p $(dir $@)
	clang $(filter-out -mno-sse -mno-sse2 -mno-mmx -Os,$(MEDIA_CFLAGS)) -O2 -march=i686 -msse -msse2 \
	      -mstack-alignment=4 -isystem $(shell clang -print-resource-dir)/include -c $< -o $@
$(BUILD)/apps/edge264/edge264_v3.o: apps/edge264/src/edge264.c apps/edge264/pico_platform.h apps/pico_cpu.h
	@mkdir -p $(dir $@)
	clang $(EDGE264_SIMD) -msse2 -msse3 -mssse3 -msse4.1 -msse4.2 -mpopcnt '-DVARIANT=3' '-DADD_VARIANT(f)=f##_v3' -c $< -o $@

# ---- programs --------------------------------------------------------
$(BUILD)/apps:
	@mkdir -p $(BUILD)/apps

$(BUILD)/apps/crt0.o: apps/crt0.c apps/picoapp.h | $(BUILD)/apps
	$(CC) $(APP_CFLAGS) -c $< -o $@

$(BUILD)/apps/%.o: apps/%.c apps/picoapp.h | $(BUILD)/apps
	$(CC) $(APP_CFLAGS) -c $< -o $@

# -q keeps the relocation records in the ELF; mkpico.py turns them into the
# list that lets the kernel load a program at any address
$(BUILD)/apps/browser.o: apps/browser_youtube.h apps/browser_sites.h

$(BUILD)/apps/browser.elf: $(BUILD)/apps/crt0.o $(BROWSER_OBJ) apps/app.ld $(PICO_LIBGCC)
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none \
	      --no-warn-rwx-segments -q -o $@ $(BUILD)/apps/crt0.o \
	      $(BROWSER_OBJ) $(PICO_LIBGCC)


# The desktop carries the built-in Yosemite photo wallpaper: a JPEG decoded by
# stb_image (menu_photo.c, Browser libc) at start-up.  The generated header is
# kept in the tree; `make photo-wallpaper` regenerates it (needs Pillow).
$(BUILD)/apps/menu_photo.o: apps/menu_photo.c apps/menu_photo.h apps/menu_photo_data.h apps/stb_image.h apps/picoapp.h | $(BUILD)/apps
	$(CC) $(BROWSER_CFLAGS) -w -c $< -o $@
$(BUILD)/apps/menu.elf: $(BUILD)/apps/crt0.o $(BUILD)/apps/menu.o $(BUILD)/apps/menu_photo.o \
  $(BUILD)/apps/qjslibc/pico_libc.o $(BUILD)/apps/qjslibc/setjmp32.o apps/app.ld $(PICO_LIBGCC)
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none --no-warn-rwx-segments -q -o $@ \
	      $(BUILD)/apps/crt0.o $(BUILD)/apps/menu.o $(BUILD)/apps/menu_photo.o \
	      $(BUILD)/apps/qjslibc/pico_libc.o $(BUILD)/apps/qjslibc/setjmp32.o $(PICO_LIBGCC)
.PHONY: photo-wallpaper
photo-wallpaper:
	python3 tools/mkphotowall.py wallpapers/el-capitan-original.jpg apps/menu_photo_data.h 1600

STORE_CRYPTO := $(patsubst %,${BUILD}/apps/storecrypto/%.o,verify sha512 ge fe sc)
$(BUILD)/apps/storecrypto/%.o: apps/storecrypto/%.c
	@mkdir -p $(dir $@)
	$(CC) $(APP_CFLAGS) -Iapps/qjslibc/include -w -c $< -o $@
$(BUILD)/apps/store_sha256.o: apps/store_sha256.c apps/picoapp.h | $(BUILD)/apps
	$(CC) $(APP_CFLAGS) -c $< -o $@
$(BUILD)/apps/store.o: apps/store_drivers.inc

$(BUILD)/apps/store.elf: $(BUILD)/apps/crt0.o $(BUILD)/apps/store.o $(BUILD)/apps/store_sha256.o $(STORE_CRYPTO) apps/app.ld $(PICO_LIBGCC)
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none --no-warn-rwx-segments -q -o $@ $(BUILD)/apps/crt0.o $(BUILD)/apps/store.o $(BUILD)/apps/store_sha256.o $(STORE_CRYPTO) $(PICO_LIBGCC)

$(BUILD)/apps/%.elf: $(BUILD)/apps/crt0.o $(BUILD)/apps/%.o apps/app.ld
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none \
	      --no-warn-rwx-segments -q \
	      -o $@ $(BUILD)/apps/crt0.o $(BUILD)/apps/$*.o

$(BUILD)/apps/%.bin: $(BUILD)/apps/%.elf
	objcopy -O binary $< $@

$(BUILD)/apps/%.pico: $(BUILD)/apps/%.elf $(BUILD)/apps/%.bin tools/mkpico.py
	@python3 tools/mkpico.py $(BUILD)/apps/$*.elf $(BUILD)/apps/$*.bin $@ nm readelf

apps: $(APP_PICO)

# ---- DOOM: 78 upstream doomgeneric files plus the PicoOS platform layer
# in apps/doom/pico (input, screen, libc, fixed-point, system glue).
# doom.pico stays out of the kernel store -- it is half a megabyte and the
# floppy image has no room -- and ships on the -doom image with the WAD.
DOOM_CFLAGS := -m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie \
              -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
              -nostdlib -nostdinc -Wall -Os -Iapps -Iapps/doom/src -Iapps/doom/libc \
              -DCMAP256 -DDOOMGENERIC_RESX=320 -DDOOMGENERIC_RESY=200 -DNDEBUG \
              -Wno-unused-function -Wno-unused-variable $(PROCFLAGS) $(DEPFLAGS)
DOOM_SRC := $(wildcard apps/doom/src/*.c) $(wildcard apps/doom/pico/*.c)
DOOM_OBJ := $(patsubst apps/doom/%.c,$(BUILD)/doom/%.o,$(DOOM_SRC))

.PRECIOUS: $(BUILD)/doom/%.o $(BUILD)/doom.elf $(BUILD)/doom.bin

$(BUILD)/doom $(BUILD)/doom/src $(BUILD)/doom/pico:
	@mkdir -p $@

$(BUILD)/doom/%.o: apps/doom/%.c | $(BUILD)/doom $(BUILD)/doom/src $(BUILD)/doom/pico
	$(CC) $(DOOM_CFLAGS) -c $< -o $@

$(BUILD)/doom.elf: $(BUILD)/apps/crt0.o $(DOOM_OBJ) apps/app.ld
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none \
	      --no-warn-rwx-segments -q \
	      -o $@ $(BUILD)/apps/crt0.o $(DOOM_OBJ)

$(BUILD)/doom.bin: $(BUILD)/doom.elf
	objcopy -O binary $< $@

$(BUILD)/doom.pico: $(BUILD)/doom.elf $(BUILD)/doom.bin tools/mkpico.py
	@python3 tools/mkpico.py $(BUILD)/doom.elf $(BUILD)/doom.bin $@ nm readelf

doom: $(BUILD)/doom.pico

# ---- WinLite: the from-scratch Windows compatibility layer.  It is a
# Store download (kind 24), never part of the kernel image.
WINLITE_CFLAGS := -m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie \
              -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
              -nostdlib -nostdinc -Wall -Os -Iapps -Iapps/winlite \
              -Wno-unused-function -Wno-misleading-indentation $(PROCFLAGS) $(DEPFLAGS)
WINLITE_SRC := $(wildcard apps/winlite/*.c)
WINLITE_OBJ := $(patsubst apps/winlite/%.c,$(BUILD)/winlite/%.o,$(WINLITE_SRC))

.PRECIOUS: $(BUILD)/winlite/%.o $(BUILD)/winlite.elf $(BUILD)/winlite.bin

$(BUILD)/winlite:
	@mkdir -p $@

$(BUILD)/winlite/%.o: apps/winlite/%.c apps/winlite/wl.h | $(BUILD)/winlite
	$(CC) $(WINLITE_CFLAGS) -c $< -o $@

$(BUILD)/winlite.elf: $(BUILD)/apps/crt0.o $(WINLITE_OBJ) apps/app.ld
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none \
	      --no-warn-rwx-segments -q \
	      -o $@ $(BUILD)/apps/crt0.o $(WINLITE_OBJ) $(PICO_LIBGCC)

$(BUILD)/winlite.bin: $(BUILD)/winlite.elf
	objcopy -O binary $< $@

$(BUILD)/winlite.pico: $(BUILD)/winlite.elf $(BUILD)/winlite.bin tools/mkpico.py
	@PICO_API_MIN=29 python3 tools/mkpico.py $(BUILD)/winlite.elf $(BUILD)/winlite.bin $@ nm readelf

winlite: $(BUILD)/winlite.pico

# ---- NVHost: a from-scratch NT + WDDM host that runs NVIDIA's own 32-bit
# GeForce driver (downloaded by the user).  A Store download (kind 26).
NVHOST_CFLAGS := -m32 -march=i686 -mtune=generic -std=gnu99 -ffreestanding -fno-pie \
              -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
              -nostdlib -nostdinc -Wall -O2 -Iapps -Iapps/nvhost -mno-sse -mno-mmx \
              -Wno-unused-function $(DEPFLAGS)
NVHOST_SRC := $(wildcard apps/nvhost/*.c)
NVHOST_OBJ := $(patsubst apps/nvhost/%.c,$(BUILD)/nvhost/%.o,$(NVHOST_SRC))

.PRECIOUS: $(BUILD)/nvhost/%.o $(BUILD)/nvhost.elf $(BUILD)/nvhost.bin

$(BUILD)/nvhost:
	@mkdir -p $@

$(BUILD)/nvhost/%.o: apps/nvhost/%.c apps/nvhost/nh.h apps/nvhost/nh_nt.h apps/nvhost/nh_lzma.h apps/picoapp.h | $(BUILD)/nvhost
	$(CC) $(NVHOST_CFLAGS) -c $< -o $@

$(BUILD)/nvhost.elf: $(BUILD)/apps/crt0.o $(NVHOST_OBJ) apps/app.ld
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none \
	      --no-warn-rwx-segments -q \
	      -o $@ $(BUILD)/apps/crt0.o $(NVHOST_OBJ) $(PICO_LIBGCC)

$(BUILD)/nvhost.bin: $(BUILD)/nvhost.elf
	objcopy -O binary $< $@

$(BUILD)/nvhost.pico: $(BUILD)/nvhost.elf $(BUILD)/nvhost.bin tools/mkpico.py
	@PICO_API_MIN=31 python3 tools/mkpico.py $(BUILD)/nvhost.elf $(BUILD)/nvhost.bin $@ nm readelf

nvhost: $(BUILD)/nvhost.pico

# ---- Download Manager: a from-scratch segmented downloader.  A Store
# download (kind 25), never part of the kernel image.
$(BUILD)/dlmgr:
	@mkdir -p $@

$(BUILD)/dlmgr/dlmgr.o: apps/dlmgr/dlmgr.c apps/picoapp.h | $(BUILD)/dlmgr
	$(CC) $(APP_CFLAGS) -c $< -o $@

$(BUILD)/dlmgr.elf: $(BUILD)/apps/crt0.o $(BUILD)/dlmgr/dlmgr.o apps/app.ld
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none \
	      --no-warn-rwx-segments -q \
	      -o $@ $(BUILD)/apps/crt0.o $(BUILD)/dlmgr/dlmgr.o $(PICO_LIBGCC)

$(BUILD)/dlmgr.bin: $(BUILD)/dlmgr.elf
	objcopy -O binary $< $@

$(BUILD)/dlmgr.pico: $(BUILD)/dlmgr.elf $(BUILD)/dlmgr.bin tools/mkpico.py
	@PICO_API_MIN=26 python3 tools/mkpico.py $(BUILD)/dlmgr.elf $(BUILD)/dlmgr.bin $@ nm readelf

dlmgr: $(BUILD)/dlmgr.pico

# the programs, turned into C arrays the kernel links in
$(BUILD)/apps_data.c $(BUILD)/apps.papp &: $(APP_PICO) tools/mkapps.py tools/addapp.py tools/lzss.py
	@python3 tools/mkapps.py $(BUILD)/apps_data.c $(BUILD)/apps.papp $(APP_PICO)

$(BUILD)/apps_data.o: $(BUILD)/apps_data.c
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel.elf: $(OBJ)
	$(LD) $(LDFLAGS) -o $@ $(OBJ)
	@addr=$$(nm $@ | awk '$$3 == "real_boot" {print "0x" $$1}'); \
	 if [ "$$addr" != "0x00010100" ]; then \
	   echo "*** real_boot is $$addr, expected 0x00010100 ***"; \
	   rm -f $@; exit 1; \
	 fi

# --set-section-flags makes objcopy emit zeroes for .bss, so the loader
# allocates (and the boot sector loads) space for it too.  Only this core is
# constrained to conventional memory; applications form a separate PAPP.
$(BUILD)/kernel-core.bin: $(BUILD)/kernel.elf
	objcopy -O binary --set-section-flags .bss=alloc,load,contents $< $@
	@sz=$$(stat -c%s $@); limit=$$((0x80000 - 0x10000)); \
	 if [ $$sz -gt $$limit ]; then \
	   echo "*** low kernel is $$sz bytes, the limit is $$limit ***"; \
	   rm -f $@; exit 1; \
	 else \
	   echo "kernel core : $$sz bytes, $$((limit - sz)) bytes below the loader ceiling"; \
	 fi

$(BUILD)/kernel.bin: $(BUILD)/kernel-core.bin $(BUILD)/apps.papp tools/mkkernel.py tools/kernel_layout.py
	python3 tools/mkkernel.py $(BUILD)/kernel-core.bin $(BUILD)/apps.papp $@

$(BUILD)/boot.o: boot/boot.S | $(BUILD)
	$(CC) -m32 -c $< -o $@

$(BUILD)/boot.elf: $(BUILD)/boot.o
	$(LD) -m elf_i386 -Ttext 0x7C00 -o $@ $<

$(BUILD)/boot.bin: $(BUILD)/boot.elf
	objcopy -O binary $< $@

$(IMG).img: $(BUILD)/boot.bin $(BUILD)/kernel.bin $(PKI_PACKAGE)
	python3 tools/mkimage.py $(BUILD)/boot.bin $(BUILD)/kernel.bin $(IMG).img $(BUILD)/boot.elf
	python3 tools/addapp.py $(IMG).img $(PKI_PACKAGE)

# Where the shareware WAD lives for developers who still want a preinstalled
# DOOM image (make PRO=1 doom, then a manual addapp).  The shipped images do
# NOT carry DOOM or Quake any more: both are Store downloads, so the default
# images stay lean and nothing game-related is baked in.
#
# (There used to be a separate $(IMG)-doom.img here. It is gone: a 16-bit
# boot sector cannot load 4.6 MB -- it wraps at 1 MB and wipes itself --
# so that disk never booted.)
DOOM_WAD ?= doom1.wad
PKI_PACKAGE ?= TinyTownDeluxe.pki

clean:
	rm -rf $(BUILD) picoos*.img picoos*.iso PicoOS-*.img PicoOS-*.iso extra

# ---- UEFI loader (no gnu-efi: linked straight to a PE32+ application)
$(BUILD)/loader.o: efi/loader.c efi/uefi.h | $(BUILD)
	$(CC) $(EFI_CFLAGS) -c $< -o $@

$(BUILD)/nolib.o: efi/nolib.c efi/uefi.h | $(BUILD)
	$(CC) $(EFI_CFLAGS) -c $< -o $@

$(BUILD)/efi_trampoline.o: efi/trampoline.S | $(BUILD)
	$(CC) -c $< -o $@

# The loader is fully position-independent (verified: no absolute
# addressing anywhere), so the firmware can park it at any address with
# no base relocations to apply.
$(BUILD)/BOOTX64.EFI: $(BUILD)/loader.o $(BUILD)/nolib.o $(BUILD)/efi_trampoline.o
	$(LD) -m i386pep --oformat pei-x86-64 -pie --subsystem 10 \
	  --entry efi_main --image-base 0 -o $@ $^

# one image that boots on a 486 through the boot sector and on a modern
# machine through the EFI system partition.  No games are baked in: DOOM
# and Quake come from the Store.
$(IMG)-usb.img: $(BUILD)/boot.bin $(BUILD)/kernel.bin $(BUILD)/BOOTX64.EFI \
  $(PKI_PACKAGE) tools/mkhybrid.py
	python3 tools/mkhybrid.py $(BUILD)/boot.bin $(BUILD)/kernel.bin \
	  $(BUILD)/BOOTX64.EFI $(IMG)-usb.img $(BUILD)/boot.elf
	python3 tools/addapp.py $(IMG)-usb.img $(PKI_PACKAGE)

# The same stick with an 8 MiB FAT16 partition instead of a 64 MiB FAT32 one:
# 9 MB to write instead of 65, which is the difference between landing and
# not on a stick that has started refusing writes part of the way through.
#
# Note: an older comment here claimed OVMF will not boot a FAT16 ESP --
# that was measured while the UEFI loader itself crashed on startup (its
# ST/BS globals went through a broken GOT indirection; fixed by marking
# them hidden so the compiler emits direct accesses). With the fixed
# loader this image boots fine under both BIOS and UEFI/OVMF. The 65 MB
# FAT32 one remains for real UEFI-only hardware with picky firmware.
$(IMG)-usb-small.img: $(BUILD)/boot.bin $(BUILD)/kernel.bin $(BUILD)/BOOTX64.EFI \
  $(PKI_PACKAGE) tools/mkhybrid.py
	PICO_ESP_SECTORS=16384 PICO_ESP_FAT=16 PICO_PERSIST_SECTORS=131072 python3 tools/mkhybrid.py \
	  $(BUILD)/boot.bin $(BUILD)/kernel.bin $(BUILD)/BOOTX64.EFI \
	  $(IMG)-usb-small.img $(BUILD)/boot.elf
	python3 tools/addapp.py $(IMG)-usb-small.img $(PKI_PACKAGE)

# the user-facing copy of the small stick, under a name that says it
PicoOS-USB.img: $(IMG)-usb-small.img
	cp $< $@

extra/$(IMG)-uefi-only.img: $(BUILD)/kernel.bin $(BUILD)/BOOTX64.EFI tools/mkgpt.py
	@mkdir -p extra
	python3 tools/mkgpt.py $(BUILD)/BOOTX64.EFI $(BUILD)/kernel.bin $@

# a CD that boots both ways: El Torito floppy emulation for BIOS, and the
# EFI system partition as an alternative boot image for UEFI
$(BUILD)/isohbr.o: boot/isohbr.S | $(BUILD)
	$(CC) -m32 -c $< -o $@

$(BUILD)/isohbr.elf: $(BUILD)/isohbr.o
	$(LD) -m elf_i386 -Ttext 0x7C00 -o $@ $<

$(BUILD)/isohbr.bin: $(BUILD)/isohbr.elf $(BUILD)/kernel.bin $(IMG).img
	objcopy -O binary $< $@
	python3 tools/mkisombr.py $@ $(BUILD)/isohbr.elf $(BUILD)/kernel.bin $(IMG).img

# The EFI half of the CD: a small FAT image carrying the loader and the
# kernel, the way the big dd-out of the usb image did, without the 64 MiB.
# The kernel the ISO boots: padded to a sector, plus the app archive with
# the TinyTown PKI.  No DOOM/Quake here either -- the games are Store
# downloads now, so the CD stays lean.
# The archive starts at the first sector boundary after the kernel, which
# is exactly where the kernel looks for it (see kernel/papp.c).
$(BUILD)/kern_doom.bin: $(BUILD)/kernel.bin $(PKI_PACKAGE) tools/mkiso_kernel.py
	python3 tools/mkiso_kernel.py $(BUILD)/kernel.bin $@ \
	  TinyTownDeluxe.pki=$(PKI_PACKAGE)
$(BUILD)/efi.img: $(BUILD)/BOOTX64.EFI $(BUILD)/kern_doom.bin
	python3 tools/mkesp.py $@ 16384 EFI/BOOT/BOOTX64.EFI=$(BUILD)/BOOTX64.EFI \
	  picoos/kernel.bin=$(BUILD)/kern_doom.bin

$(IMG).iso: $(IMG).img $(BUILD)/efi.img $(BUILD)/isohbr.bin
	@mkdir -p $(BUILD)/iso/EFI/BOOT $(BUILD)/iso/PICOOS && cp $(IMG).img $(BUILD)/iso/
	@cp $(BUILD)/efi.img $(BUILD)/iso/efi.img
	@cp $(BUILD)/BOOTX64.EFI $(BUILD)/iso/EFI/BOOT/BOOTX64.EFI
	@cp $(BUILD)/kern_doom.bin $(BUILD)/iso/PICOOS/KERNEL.BIN
	@python3 -c "import sys; sys.path.insert(0,'tools'); import mkesp; open('$(BUILD)/iso/PICOOS/DISPLAY.TXT','wb').write(mkesp.DISPLAY_TXT)"
	@python3 tools/mkpersist.py $(BUILD)/iso/PICOOS/PERSIST.BIN
	@xorrisofs -quiet -o $(IMG).iso -V PICOOS \
	  -b $(IMG).img -c boot.cat \
	  -eltorito-alt-boot -e efi.img -no-emul-boot \
	  -isohybrid-mbr $(BUILD)/isohbr.bin -isohybrid-gpt-basdat \
	  $(BUILD)/iso/ \
	  || echo "(xorriso missing -- skipping the ISO, the .img files still work)"
	@python3 tools/mkisoesp.py $(IMG).iso


# boot it in an emulator
run: $(IMG).img
	qemu-system-i386 -drive file=$(IMG).img,format=raw,if=floppy -m 8

run-hd: $(IMG).img
	qemu-system-i386 -drive file=$(IMG).img,format=raw,if=ide -boot c -m 8

run-iso: $(IMG).iso
	qemu-system-i386 -cdrom $(IMG).iso -boot d -m 8

# the machine this thing was actually designed for
run-486: $(IMG).img
	qemu-system-i386 -cpu 486 -m 2 -drive file=$(IMG).img,format=raw,if=floppy

# needs OVMF installed (package ovmf)
run-uefi: picoos-hybrid.img
	qemu-system-x86_64 -bios /usr/share/ovmf/OVMF.fd \
	  -drive file=picoos-hybrid.img,format=raw,if=ide -m 256

.PHONY: all clean run run-hd run-iso run-486 run-uefi

# vgaintr.o must stay within the first 64 KB after 0x10000: the 16-bit code
# segment in vgaintr.S has base 0x10000 and reaches exactly that far.
# entry.o and the fixed-address realboot.o come first; keep vgaintr.o next.

# Header changes must rebuild every affected object.  Without these generated
# dependency files a mixed API-v18/v19 tree can look like a successful build.
-include $(wildcard $(BUILD)/*.d $(BUILD)/net/*.d $(BUILD)/stubs/*.d \
         $(BUILD)/apps/*.d $(BUILD)/apps/quickjs/*.d \
         $(BUILD)/apps/qjslibc/*.d $(BUILD)/apps/qjslibc/math/*.d)

# The old `quake-image` target that baked Quake behind the persistence area
# is gone on purpose: nothing game-related ships pre-installed any more.
# Build the pieces for the Store instead:
#     make PRO=1 doom                 -> build/doom.pico
#     sh apps/quake/pico/build.sh     -> build/quake/quake.pico
# then package them with tools/mkpki.py (see README.md, "Store packages").

# ---- downloadable drivers (.pdrv, include/kdrv.h): built against the
# kernel's types, linked like a program, signed with the store key.
DRV_CFLAGS := -m32 -march=i386 -mtune=i386 -std=gnu99 -ffreestanding -fno-pie \
              -fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
              -nostdlib -nostdinc -Wall -Wextra -Os -Iinclude -Idrivers -DPICO_PRO
STORE_KEY ?= ../../../store_private_key.pem
DRV_META_net_virtio  := id=net-virtio "name=VirtIO network card" ver=1.0 cat=net match=1af4:1000
DRV_META_net_igb     := id=net-igb "name=Intel I210/I211/I350/82576 network" ver=1.0 cat=net match=8086:10c9,8086:10e6,8086:10e7,8086:10e8,8086:1526,8086:150a,8086:1518,8086:150d,8086:1533,8086:1536,8086:1537,8086:1538,8086:157b,8086:157c,8086:1539,8086:1521,8086:1522,8086:1523,8086:1524
DRV_META_audio_es1370 := id=audio-es1370 "name=Ensoniq AudioPCI ES1370 sound" ver=1.0 cat=audio match=1274:5000
DRV_META_disk_ahci   := id=disk-ahci "name=SATA disks (AHCI), read-only" ver=1.0 cat=storage match=class:01.06
DRV_META_disk_nvme   := id=disk-nvme "name=NVMe SSDs, read-only" ver=1.0 cat=storage match=class:01.08
DRV_META_cpu_intel   := id=cpu-intel "name=Intel CPU power meter (RAPL)" ver=1.0 cat=cpu match=cpu:intel
DRV_META_cpu_amd     := id=cpu-amd "name=AMD Ryzen/FX temperature + power" ver=1.0 cat=cpu match=cpu:amd
DRV_NAMES := $(patsubst drivers/%.c,%,$(filter-out drivers/drv_crt.c,$(wildcard drivers/*.c)))
DRV_PDRV  := $(patsubst %,$(BUILD)/drivers/%.pdrv,$(DRV_NAMES))
$(BUILD)/drivers/%.o: drivers/%.c drivers/drv.h include/kdrv.h
	@mkdir -p $(dir $@)
	$(CC) $(DRV_CFLAGS) -c $< -o $@
$(BUILD)/drivers/%.elf: $(BUILD)/drivers/drv_crt.o $(BUILD)/drivers/%.o apps/app.ld
	$(LD) -m elf_i386 -T apps/app.ld -nostdlib --build-id=none --no-warn-rwx-segments -q -o $@ $(BUILD)/drivers/drv_crt.o $(BUILD)/drivers/$*.o $(PICO_LIBGCC)
$(BUILD)/drivers/%.bin: $(BUILD)/drivers/%.elf
	objcopy -O binary $< $@
$(BUILD)/drivers/%.pico: $(BUILD)/drivers/%.elf $(BUILD)/drivers/%.bin tools/mkpico.py
	@python3 tools/mkpico.py $(BUILD)/drivers/$*.elf $(BUILD)/drivers/$*.bin $@ nm readelf
$(BUILD)/drivers/%.pdrv: $(BUILD)/drivers/%.pico tools/mkpdrv.py
	@python3 tools/mkpdrv.py $@ $< $(STORE_KEY) $(DRV_META_$*)
drivers: $(DRV_PDRV)
.PHONY: drivers
