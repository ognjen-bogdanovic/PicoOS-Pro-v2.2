/* PicoOS UEFI loader.
 *
 * The firmware hands us a 64-bit long-mode machine with paging on and no
 * BIOS at all. The kernel is a 32-bit protected-mode binary that expects a
 * framebuffer instead of VGA text memory. So this loader has to:
 *
 *   1. find the graphics output protocol and grab the framebuffer
 *   2. read \picoos\kernel.bin off the volume we booted from
 *   3. place it at physical 0x10000
 *   4. work out which chunk of RAM the kernel may use as a heap
 *   5. exit boot services
 *   6. leave long mode and jump to the kernel in 32-bit protected mode
 */

#include "uefi.h"   /* minimal headers, no gnu-efi needed (see uefi.h) */

#define KERNEL_PHYS    0x00010000
#define BOOTINFO_PHYS  0x00005000
#define BOOTINFO_MAGIC 0x30434950u      /* 'PIC0' */

typedef struct {
    UINT32 magic;
    UINT32 firmware;       /* 1 = UEFI */
    UINT32 fb_base;
    UINT32 fb_width;
    UINT32 fb_height;
    UINT32 fb_pitch;
    UINT32 fb_bpp;
    UINT32 fb_bgr;
    UINT32 heap_base;
    UINT32 heap_size;
    UINT32 archive_addr;   /* PAPP archive in RAM, 0 = behind the kernel */
    UINT32 archive_size;
    UINT32 flags;          /* bit 0: text boot (picoos\boot.txt starts with 't') */
    UINT32 rsdp;           /* ACPI RSDP physical address (below 4 GB), 0 = unknown */
    UINT32 native;         /* EDID native size, w<<16|h, 0 = unknown */
    UINT32 mode_count;     /* usable GOP modes, for the Display window */
    UINT32 modes[40];      /* w<<16|h each; must match BOOT_MAX_MODES */
    UINT32 heap2_base;     /* second block of RAM, 0 = none */
    UINT32 heap2_size;
} bootinfo_t;

/* Implemented in trampoline.S. Explicitly System V: the rest of this file
 * is built for the Microsoft ABI that UEFI requires, and getting this wrong
 * means jumping to a garbage address. */
extern void __attribute__((sysv_abi))
enter_kernel32(UINT64 entry, UINT64 bootinfo, UINT64 pae_cr3);

/* Quiet boot: the normal path shows no loader text and no colour flashes, so
 * the kernel's boot animation is the first thing on screen.  Errors (die(),
 * red/magenta/yellow/cyan signals) are always shown.  Build with
 * -DLOADER_VERBOSE to get the old stage-by-stage diagnostics back. */
#ifdef LOADER_VERBOSE
#define QPrint(...)        Print(__VA_ARGS__)
#define QSIGNAL(r,g,b,h)   signal_colour(r,g,b,h)
#else
#define QPrint(...)        ((void)0)
#define QSIGNAL(r,g,b,h)   signal_colour(0,0,0,0)
#endif
static EFI_GUID gop_guid  = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_GUID lip_guid  = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID sfsp_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

/* ---- saying something without a working text console -------------------
 *
 * On a real machine the firmware's text console is not reliable once the
 * graphics mode has been touched, and after ExitBootServices it is gone
 * altogether. A boot that fails there shows a black screen and tells you
 * nothing, which is exactly the situation this exists to end.
 *
 * Blt is the one output that always works: it is part of every graphics
 * output protocol, including the Blt-only ones that have no framebuffer
 * address at all. So each stage of the boot floods the screen with a
 * colour. A machine that stops half way is then still telling you where,
 * from across the room, with no serial cable and no second computer:
 *
 *     blue     the loader is running and found the graphics protocol
 *     green    the kernel file was read off the EFI partition
 *     white    handing over to the kernel; the screen is now the kernel's
 *     red      the video mode is one a 32-bit kernel cannot draw on
 *     magenta  \picoos\kernel.bin is missing or unreadable
 *     yellow   the firmware would not release control (ExitBootServices)
 *     cyan     the firmware left too little memory
 *
 * Black straight after the vendor logo means none of this ran at all.
 */
static UINT32 *sig_fb = NULL;         /* set once the framebuffer checks out */
static int    bs_gone  = 0;           /* 1 after ExitBootServices */
static UINT32 sig_pitch, sig_w, sig_h, sig_bgr;

static void signal_colour(UINT8 r, UINT8 g, UINT8 b, UINTN hold_us)
{
    if (!sig_fb) return;

    UINT32 px = sig_bgr ? ((UINT32)r << 16) | ((UINT32)g << 8) | b
                        : ((UINT32)b << 16) | ((UINT32)g << 8) | r;
    for (UINT32 y = 0; y < sig_h; y++) {
        UINT32 *row = (UINT32 *)((UINT8 *)sig_fb + (UINTN)y * sig_pitch);
        for (UINT32 x = 0; x < sig_w; x++) row[x] = px;
    }
    if (!hold_us) return;

    /* Stall is a boot service, and the last colour we paint is deliberately
     * after ExitBootServices -- at which point calling one is a fault, not
     * an error code. That mistake is exactly what this comment is here to
     * stop the next person making. */
    if (!bs_gone) {
        uefi_call_wrapper(BS->Stall, 1, hold_us);
    } else {
        volatile UINT64 spin = hold_us * 40ULL;
        while (spin--) __asm__ __volatile__("pause");
    }
}

/* a few bytes out of the 16550, for the machine on the other side of
 * the serial cable: a loader that can say what it is doing is a loader
 * you can debug on real hardware. These are port instructions, not
 * memory writes: 0x3F8 is an address on the IO bus, not in RAM. */
static void ser_out(UINT8 v, UINT16 port)
{
    __asm__ __volatile__("outb %0, %1" : : "a"(v), "d"(port));
}

static UINT8 ser_in(UINT16 port)
{
    UINT8 v;
    __asm__ __volatile__("inb %1, %0" : "=a"(v) : "d"(port));
    return v;
}

static void ser_init(void)
{
    static int on;
    if (on) return;
    on = 1;
    ser_out(0x80, 0x3FB);            /* divisor latch on            */
    ser_out(0x01, 0x3F8);            /* 115200 baud                 */
    ser_out(0x00, 0x3F9);
    ser_out(0x03, 0x3FB);            /* 8 bits, no parity           */
}

static void ser_puts(const char *s)
{
    ser_init();
    for (; *s; s++) {
        int t;
        for (t = 0; t < 100000 && !(ser_in(0x3FD) & 0x20); t++) { }
        ser_out((UINT8)*s, 0x3F8);
    }
}

static void ser_dec(UINT32 v)
{
    char b[12]; int i = 0, n = 0; unsigned u = v;
    if (!u) b[i++] = '0';
    while (u) { b[i++] = (char)('0' + u % 10); u /= 10; }
    char o[12];
    while (i) o[n++] = b[--i];
    o[n] = 0;
    ser_puts(o);
}

static void die(CHAR16 *msg)
{
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut,
                      EFI_LIGHTRED | EFI_BACKGROUND_BLACK);
    Print(L"\r\nPicoOS loader: %s\r\n", msg);
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut,
                      EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
    Print(L"Press any key to return to the firmware.\r\n");
    UINTN i;
    uefi_call_wrapper(BS->WaitForEvent, 3, 1, &ST->ConIn->WaitForKey, &i);
}

/* ---- pick a graphics mode ----------------------------------------------
 *
 * Order of preference:
 *   1. \picoos\display.txt on this volume ("1280x1024"), for people whose
 *      screen reports nothing useful - it can be edited from any PC;
 *   2. the screen's own (native) resolution, read from its EDID;
 *   3. the mode the firmware is already in, when it is big enough;
 *   4. the largest mode, preferring the screen's shape.
 * The old loader preferred 1024x768 above everything else, so most modern
 * screens ended up in 1024x768 instead of their real resolution.
 *
 * Calling SetMode is not free: on some firmware it tears down the text
 * console and the loader's own messages vanish. The kernel draws on the
 * framebuffer itself, so that only costs the few loader lines. */
/* Portrait screens (1080x1920, 1200x1920) and 1440p/1600p ones are fine;
 * the pixel cap keeps the desktop's two 8-bit buffers sensible. */
#define MAX_W 2560
#define MAX_H 2560
#define MAX_PIXELS (2560u * 1600u)
static EFI_GUID edid_active_guid = { 0xbd8c1056, 0x9f36, 0x44ec,
                                     { 0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86 } };
static EFI_GUID edid_disc_guid   = { 0x1c0c34f6, 0xd380, 0x41fa,
                                     { 0xa0, 0x49, 0x8a, 0xd0, 0x6c, 0x1a, 0x66, 0xaa } };
typedef struct { UINT32 SizeOfEdid; UINT8 *Edid; } EDID_PROTO;

static int edid_parse(EDID_PROTO *e, UINT32 *w, UINT32 *h)
{
    if (!e || e->SizeOfEdid < 128 || !e->Edid) return 0;
    UINT8 *d = e->Edid + 54;                        /* first detailed timing = native */
    if (d[0] == 0 && d[1] == 0) return 0;           /* not a timing descriptor */
    *w = d[2] | ((UINT32)(d[4] & 0xF0) << 4);
    *h = d[5] | ((UINT32)(d[7] & 0xF0) << 4);
    return *w >= 640 && *h >= 480;
}

/* The EDID protocols live on the GOP's own child handle.  Some firmware
 * (NVIDIA GOP on many boards among them) only finds them there, not through
 * LocateProtocol, which left the loader thinking the screen was unknown. */
static int edid_native(UINT32 *w, UINT32 *h)
{
    EFI_GUID *g[2] = { &edid_active_guid, &edid_disc_guid };
    for (int i = 0; i < 2; i++) {
        EDID_PROTO *e = NULL;
        if (!EFI_ERROR(uefi_call_wrapper(BS->LocateProtocol, 3, g[i], NULL, (void **)&e)) &&
            edid_parse(e, w, h)) return 1;
    }
    UINTN n = 0; EFI_HANDLE *hs = NULL;
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, (UINTN)2, &gop_guid, NULL, &n, &hs)) || !hs)
        return 0;
    int ok = 0;
    for (UINTN k = 0; k < n && !ok; k++)
        for (int i = 0; i < 2 && !ok; i++) {
            EDID_PROTO *e = NULL;
            if (!EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, hs[k], g[i], (void **)&e)) &&
                edid_parse(e, w, h)) ok = 1;
        }
    uefi_call_wrapper(BS->FreePool, 1, hs);
    return ok;
}

static int mode_ok(EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info)
{
    return (info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor ||
            info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) &&
           info->HorizontalResolution >= 640 && info->VerticalResolution >= 480 &&
           info->HorizontalResolution <= MAX_W && info->VerticalResolution <= MAX_H &&
           (UINT64)info->HorizontalResolution * info->VerticalResolution <= MAX_PIXELS;
}

/* what the Display window offers: every usable mode, once each */
static UINT32 g_native, g_mode_count, g_modes[40];
static void collect_modes(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop)
{
    g_mode_count = 0;
    for (UINT32 m = 0; m < gop->Mode->MaxMode && g_mode_count < 40; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info; UINTN sz;
        if (EFI_ERROR(uefi_call_wrapper(gop->QueryMode, 4, gop, m, &sz, &info))) continue;
        if (!mode_ok(info)) continue;
        UINT32 v = (info->HorizontalResolution << 16) | info->VerticalResolution;
        int dup = 0;
        for (UINT32 k = 0; k < g_mode_count; k++) if (g_modes[k] == v) dup = 1;
        if (!dup) g_modes[g_mode_count++] = v;
    }
}

static UINT32 parse_dec(const char *s, int *i)
{
    UINT32 v = 0;
    while (s[*i] == ' ' || s[*i] == '\t') (*i)++;
    while (s[*i] >= '0' && s[*i] <= '9') { v = v * 10 + (UINT32)(s[*i] - '0'); (*i)++; }
    return v;
}

/* \picoos\display.txt: "1280x1024" (or "auto"). Anything else is ignored. */

/* \picoos\boot.txt: first letter "a" = boot animation. Anything else, or no
 * file at all, means a text boot (every boot line on screen with timings),
 * which is what bring-up on a new machine needs. */
/* The ACPI root pointer lives in the UEFI configuration table, not in the BIOS
 * areas the kernel used to scan. Prefer the ACPI 2.0 entry. */
static UINT32 find_rsdp(void)
{
    static const EFI_GUID acpi2 = { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } };
    static const EFI_GUID acpi1 = { 0xeb9d2d30, 0x2d88, 0x11d3, { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0xd4 } };
    UINT64 found = 0;
    for (UINTN pass = 0; pass < 2 && !found; pass++) {
        const EFI_GUID *g = pass == 0 ? &acpi2 : &acpi1;
        for (UINTN i = 0; i < ST->NumberOfTableEntries; i++) {
            const EFI_GUID *v = &ST->ConfigurationTable[i].VendorGuid;
            int same = v->Data1 == g->Data1 && v->Data2 == g->Data2 && v->Data3 == g->Data3;
            for (int k = 0; k < 8 && same; k++) same = v->Data4[k] == g->Data4[k];
            if (same) { found = (UINT64)(UINTN)ST->ConfigurationTable[i].VendorTable; break; }
        }
    }
    return found && found < 0xFFFFFFFFULL ? (UINT32)found : 0;
}

static int has_word(const char *b, UINTN n, const char *w)
{
    UINTN wl = 0; while (w[wl]) wl++;
    for (UINTN i = 0; i + wl <= n; i++) {
        UINTN k = 0; while (k < wl && b[i + k] == w[k]) k++;
        if (k == wl) return 1;
    }
    return 0;
}

static UINT32 boot_flags(EFI_HANDLE image)
{
    /* defaults: text boot, everything on */
    EFI_LOADED_IMAGE *li;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    EFI_FILE_HANDLE root, file;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, image, &lip_guid, (void **)&li))) return 1;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, li->DeviceHandle, &sfsp_guid, (void **)&fs))) return 1;
    if (EFI_ERROR(uefi_call_wrapper(fs->OpenVolume, 2, fs, &root))) return 1;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &file, L"\\picoos\\boot.txt",
                                    EFI_FILE_MODE_READ, 0))) return 1;
    char buf[96];
    UINTN got = sizeof buf - 1;
    EFI_STATUS st = uefi_call_wrapper(file->Read, 3, file, &got, buf);
    uefi_call_wrapper(file->Close, 1, file);
    if (EFI_ERROR(st) || got == 0) return 1;
    buf[got] = 0;
    for (UINTN i = 0; i < got; i++) if (buf[i] >= 'A' && buf[i] <= 'Z') buf[i] = (char)(buf[i] + 32);
    UINT32 f = 1;
    #define HAS(w) has_word(buf, got, w)
    if (HAS("anim")) f &= ~1u;
    if (HAS("noi2c")) f |= 2;
    if (HAS("nousb")) f |= 4;
    if (HAS("nopoll")) f |= 8;
    #undef HAS
    return f;
}

static int display_cfg(EFI_HANDLE image, UINT32 *w, UINT32 *h)
{
    EFI_LOADED_IMAGE *li;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    EFI_FILE_HANDLE root, file;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, image, &lip_guid, (void **)&li))) return 0;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, li->DeviceHandle, &sfsp_guid, (void **)&fs))) return 0;
    if (EFI_ERROR(uefi_call_wrapper(fs->OpenVolume, 2, fs, &root))) return 0;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &file, L"\\picoos\\display.txt",
                                    EFI_FILE_MODE_READ, 0))) return 0;
    char buf[64];
    UINTN got = sizeof buf - 1;
    EFI_STATUS st = uefi_call_wrapper(file->Read, 3, file, &got, buf);
    uefi_call_wrapper(file->Close, 1, file);
    if (EFI_ERROR(st)) return 0;
    buf[got] = 0;
    int i = 0;
    *w = parse_dec(buf, &i);
    if (buf[i] != 'x' && buf[i] != 'X' && buf[i] != '*') return 0;
    i++;
    *h = parse_dec(buf, &i);
    return *w >= 640 && *h >= 480;
}

static int find_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, UINT32 w, UINT32 h)
{
    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info; UINTN sz;
        if (EFI_ERROR(uefi_call_wrapper(gop->QueryMode, 4, gop, m, &sz, &info))) continue;
        if (mode_ok(info) && info->HorizontalResolution == w && info->VerticalResolution == h)
            return (int)m;
    }
    return -1;
}

static void use_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *gop, int m, const char *why)
{
    ser_puts("gop: ");
    ser_puts(why);
    ser_puts(": ");
    if ((UINT32)m != gop->Mode->Mode) uefi_call_wrapper(gop->SetMode, 2, gop, (UINT32)m);
    ser_dec(gop->Mode->Info->HorizontalResolution);
    ser_puts("x");
    ser_dec(gop->Mode->Info->VerticalResolution);
    ser_puts("\r\n");
}

static EFI_GRAPHICS_OUTPUT_PROTOCOL *setup_gop(EFI_HANDLE image)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    EFI_STATUS st = uefi_call_wrapper(BS->LocateProtocol, 3,
                                      &gop_guid, NULL, (void **)&gop);
    if (EFI_ERROR(st) || !gop) return NULL;

    collect_modes(gop);
    {
        UINT32 ew, eh;
        if (edid_native(&ew, &eh)) g_native = (ew << 16) | eh;
    }
    UINT32 w = 0, h = 0;
    int m;
    if (display_cfg(image, &w, &h) && (m = find_mode(gop, w, h)) >= 0) {
        use_mode(gop, m, "display.txt");
        return gop;
    }
    UINT32 nw = 0, nh = 0;
    int have_native = edid_native(&nw, &nh);
    if (have_native) {
        ser_puts("gop: screen native ");
        ser_dec(nw); ser_puts("x"); ser_dec(nh); ser_puts("\r\n");
        if ((m = find_mode(gop, nw, nh)) >= 0) { use_mode(gop, m, "native"); return gop; }
    }

    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *cur = gop->Mode->Info;
    /* the firmware mode is fine when it is not tiny (and, if the screen's
     * native size is known, when nothing larger fits that screen) */
    UINT32 best = gop->Mode->Mode;
    UINTN  best_score = 0;
    for (UINT32 k = 0; k < gop->Mode->MaxMode; k++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info; UINTN sz;
        if (EFI_ERROR(uefi_call_wrapper(gop->QueryMode, 4, gop, k, &sz, &info))) continue;
        if (!mode_ok(info)) continue;
        UINT32 iw = info->HorizontalResolution, ih = info->VerticalResolution;
        if (have_native && (iw > nw || ih > nh)) continue;     /* would not fit the panel */
        UINTN score = (UINTN)iw * ih;
        /* same shape as the screen: no stretched picture */
        if (have_native && (UINT64)iw * nh == (UINT64)ih * nw) score += 100000000;
        if (score > best_score) { best_score = score; best = k; }
    }
    if (best_score == 0) {
        if (mode_ok(cur)) { use_mode(gop, (int)gop->Mode->Mode, "keep firmware mode"); return gop; }
        return gop;
    }
    if (!have_native) {
        /* Nothing known about the screen.  The old loader kept the firmware
         * mode here, which on most desktop cards is 1024x768 - the "stuck at
         * 1024" bug.  A GPU's GOP only lists modes it can drive on the
         * connected screen, so take the largest one up to 1920x1200, the
         * size practically every monitor of the last 10 years takes. */
        UINT32 b2 = gop->Mode->Mode; UINTN s2 = 0;
        for (UINT32 k = 0; k < gop->Mode->MaxMode; k++) {
            EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info; UINTN sz;
            if (EFI_ERROR(uefi_call_wrapper(gop->QueryMode, 4, gop, k, &sz, &info))) continue;
            if (!mode_ok(info)) continue;
            if (info->HorizontalResolution > 1920 || info->VerticalResolution > 1200) continue;
            UINTN sc = (UINTN)info->HorizontalResolution * info->VerticalResolution;
            /* 1920x1080 is the safest bet; then the largest that is not
             * taller than 1080 (a 1080p screen may refuse 1200 lines) */
            if (info->HorizontalResolution == 1920 && info->VerticalResolution == 1080) sc += 20000000;
            else if (info->VerticalResolution <= 1080) sc += 10000000;
            if (sc > s2) { s2 = sc; b2 = k; }
        }
        if (s2 && (!mode_ok(cur) || s2 % 10000000 > (UINTN)cur->HorizontalResolution * cur->VerticalResolution)) {
            use_mode(gop, (int)b2, "largest mode (no EDID)");
            return gop;
        }
        if (mode_ok(cur)) { use_mode(gop, (int)gop->Mode->Mode, "keep firmware mode"); return gop; }
    }
    use_mode(gop, (int)best, "largest mode");
    return gop;
}

/* ---- read the kernel from the volume this loader came from ------------ */
static EFI_STATUS load_kernel(EFI_HANDLE image, void **buf, UINTN *size)
{
    EFI_LOADED_IMAGE *li;
    EFI_STATUS st = uefi_call_wrapper(BS->HandleProtocol, 3,
                                      image, &lip_guid, (void **)&li);
    if (EFI_ERROR(st)) return st;

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    st = uefi_call_wrapper(BS->HandleProtocol, 3,
                           li->DeviceHandle, &sfsp_guid, (void **)&fs);
    if (EFI_ERROR(st)) return st;

    EFI_FILE_HANDLE root, file;
    st = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(st)) return st;

    st = uefi_call_wrapper(root->Open, 5, root, &file, L"\\picoos\\kernel.bin",
                           EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(st))
        st = uefi_call_wrapper(root->Open, 5, root, &file, L"\\KERNEL.BIN",
                               EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(st)) return st;

    /* how big is it? */
    UINTN info_sz = SIZE_OF_EFI_FILE_INFO + 256;
    EFI_FILE_INFO *info;
    st = uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, info_sz,
                           (void **)&info);
    if (EFI_ERROR(st)) return st;
    EFI_GUID fi_guid = EFI_FILE_INFO_ID;
    st = uefi_call_wrapper(file->GetInfo, 4, file, &fi_guid, &info_sz, info);
    if (EFI_ERROR(st)) return st;
    UINTN fsize = info->FileSize;
    uefi_call_wrapper(BS->FreePool, 1, info);

    /* park it at exactly 0x10000, where the kernel is linked to run */
    EFI_PHYSICAL_ADDRESS addr = KERNEL_PHYS;
    UINTN pages = (fsize + 0xFFF) / 0x1000 + 1;
    st = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAddress,
                           EfiLoaderData, pages, &addr);
    if (EFI_ERROR(st)) {
        /* some firmware refuses that exact page; take any and copy later */
        addr = 0;
        st = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAnyPages,
                               EfiLoaderData, pages, &addr);
        if (EFI_ERROR(st)) return st;
    }

    /* Read in small pieces, never the whole file in one call. One call for
     * several MB turns into a single huge USB transfer, and the firmware's
     * USB 2.0 (EHCI) mass-storage driver on many boards simply never
     * finishes it: the stick in a black/grey port sat on the blue screen
     * for ever while the same stick in a blue USB 3 port booted. 64 KB per
     * call is what the firmware's own bootloaders use. A failed piece is
     * retried a few times before giving up. */
    UINTN read = 0;
    while (read < fsize) {
        UINTN want = fsize - read;
        if (want > 0x10000) want = 0x10000;
        UINTN got = want;
        int tries = 0;
        for (;;) {
            got = want;
            st = uefi_call_wrapper(file->Read, 3, file, &got,
                                   (void *)((UINTN)addr + read));
            if (!EFI_ERROR(st)) break;
            if (++tries >= 4) return st;
            /* back to where this piece started, then try again */
            uefi_call_wrapper(file->SetPosition, 2, file, (UINT64)read);
            uefi_call_wrapper(BS->Stall, 1, 50000);
        }
        if (got == 0) break;                       /* end of file */
        read += got;
    }
    uefi_call_wrapper(file->Close, 1, file);

    *buf  = (void *)(UINTN)addr;
    *size = read;
    return EFI_SUCCESS;
}

/* ---- the app archive inside KERNEL.BIN ----------------------------------
 *
 * The archive rides behind the kernel in KERNEL.BIN, but it must NOT be
 * copied down to 0x10000 with it: anything past 0xA0000 lands in the
 * VGA/BIOS hole and reads back as garbage. So the copy below stops where
 * the archive starts, and the kernel is told where the intact copy lives.
 * A missing or broken archive costs the extra files, never the boot. */

#define PAPP_MAGIC 0x50504150u        /* 'PAPP' little endian */

static UINT32 rd32(UINT8 *p)
{
    return (UINT32)p[0] | ((UINT32)p[1] << 8) |
           ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24);
}

static void find_archive(UINT8 *file, UINTN fsize,
                         UINTN *arch_off, UINT32 *arch_total)
{
    *arch_off = 0; *arch_total = 0;
    for (UINTN off = 0; off + 512 <= fsize; off += 512) {
        if (rd32(file + off) != PAPP_MAGIC) continue;
        UINT32 total = rd32(file + off + 4);
        UINT32 count = rd32(file + off + 8);
        UINT32 ver   = rd32(file + off + 12);
        if (total < 16 || total > 12u * 1024u * 1024u) continue;
        if (off + total > fsize) continue;
        if (count == 0 || count > 64) continue;
        UINT32 entsize = (ver >= 2) ? 32 : 24;
        if (16 + count * entsize > total) continue;
        *arch_off = off; *arch_total = total;
        return;
    }
}


/* ---- a framebuffer above 4 GB, reached through PAE paging -------------
 *
 * Modern GPUs (Intel Xe/Alder Lake-N and newer, anything with Resizable BAR
 * or "Above 4G decoding") put the linear framebuffer at 0x4000000000 and up.
 * A 32-bit kernel running with paging off cannot address that. So when the
 * framebuffer is high, the loader builds PAE page tables: the whole low 4 GB
 * identity-mapped with 2 MB pages (the kernel never notices), plus a window
 * at PAE_WIN where the framebuffer shows up, write-combining (PAT entry 1,
 * which the trampoline programs). The kernel is simply told the framebuffer
 * lives at the window address. Machines with a low framebuffer never take
 * this path: they boot exactly as before, paging off.
 */
#define PAE_WIN        0xF0000000u      /* just above the kernel heap limit */
#define PAE_WIN_MAXPG  32               /* 32 x 2 MB = 64 MB, covers 4K x 4 */

static UINT64 build_pae(UINT64 fb, UINT64 fbsize, UINT32 *virt_fb)
{
    UINT64 base = fb & ~0x1FFFFFULL;
    UINT64 off  = fb - base;
    UINTN  n    = (UINTN)((off + fbsize + 0x1FFFFF) >> 21);
    if (n == 0 || n > PAE_WIN_MAXPG) return 0;

    EFI_PHYSICAL_ADDRESS a = 0xFFFFFFFFULL;          /* must be below 4 GB */
    EFI_STATUS st = uefi_call_wrapper(BS->AllocatePages, 4, AllocateMaxAddress,
                                      EfiLoaderData, 7, &a);
    if (EFI_ERROR(st)) return 0;

    UINT64 *pdpt = (UINT64 *)(UINTN)a;
    UINT64 *pd   = pdpt + 512;                       /* four page directories */
    for (UINTN i = 0; i < 7 * 512; i++) pdpt[i] = 0;

    for (UINTN g = 0; g < 4; g++) {
        pdpt[g] = (a + 4096 * (1 + g)) | 1;          /* present */
        for (UINTN i = 0; i < 512; i++)              /* P | RW | PS (2 MB) */
            pd[g * 512 + i] = ((UINT64)(g * 512 + i) << 21) | 0x83;
    }
    /* The first 4 MB hold the fixed-range MTRRs (legacy VGA/ROM areas with other
     * memory types) and the kernel itself. The SDM says large pages must not
     * span differing MTRR types ("undefined", and slow even where defined), and
     * to keep large pages for addresses >= 4 MB. So 0-4 MB gets 4 KB pages. */
    UINT64 *pt = pdpt + 5 * 512;                     /* two page tables: 0-2 MB and 2-4 MB */
    for (UINTN i = 0; i < 1024; i++) pt[i] = ((UINT64)i << 12) | 0x3;
    pd[0] = (a + 4096 * 5) | 0x3;
    pd[1] = (a + 4096 * 6) | 0x3;

    UINTN first = (PAE_WIN - 0xC0000000u) >> 21;     /* index inside PD #3 */
    for (UINTN k = 0; k < n; k++)                    /* + PWT = PAT entry 1 */
        pd[3 * 512 + first + k] = (base + ((UINT64)k << 21)) | 0x83 | 0x08;

    *virt_fb = PAE_WIN + (UINT32)off;
    return a;
}

/* ---- biggest usable block of RAM below 4GB, above 1MB ----------------- */
static void find_heap(UINT32 *base, UINT32 *size)
{
    UINTN map_size = 0, map_key, desc_size;
    UINT32 desc_ver;
    EFI_MEMORY_DESCRIPTOR *map = NULL;

    uefi_call_wrapper(BS->GetMemoryMap, 5, &map_size, map, &map_key,
                      &desc_size, &desc_ver);
    map_size += 8 * desc_size;
    uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, map_size,
                      (void **)&map);
    uefi_call_wrapper(BS->GetMemoryMap, 5, &map_size, map, &map_key,
                      &desc_size, &desc_ver);

    UINT64 best_base = 0, best_size = 0;
    /* the region holding 0x400000-0x2000000, where old Windows programs
     * without relocations must run (WinLite) */
    UINT64 win_base = 0, win_size = 0;
    for (UINTN off = 0; off < map_size; off += desc_size) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + off);
        if (d->Type != EfiConventionalMemory) continue;

        UINT64 start = d->PhysicalStart;
        UINT64 end   = start + d->NumberOfPages * 4096;
        if (start < 0x200000) start = 0x200000;      /* stay clear of the kernel */
        if (end > 0xF0000000ULL) end = 0xF0000000ULL; /* 32-bit kernel, keep low */
        if (end <= start) continue;

        if (end - start > best_size) {
            best_size = end - start;
            best_base = start;
        }
        if (start <= 0x400000 && end >= 0x2000000 && end - start > win_size) {
            win_size = end - start;
            win_base = start;
        }
    }
    uefi_call_wrapper(BS->FreePool, 1, map);
    if (win_size >= 192ULL * 1024 * 1024 || (win_size && win_size >= best_size / 2)) {
        best_base = win_base;
        best_size = win_size;
    }

    /* Do not impose the historical 512 MiB policy cap.  The region was
     * already clipped to 0xF0000000 above, so its size fits the 32-bit
     * bootinfo and remains below the top PCI/ROM aperture. */
    *base = (UINT32)best_base;
    *size = (UINT32)best_size;
}

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *systab)
{
    InitializeLib(image, systab);
    ser_puts("picoos loader alive\r\n");
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
    QPrint(L"PicoOS UEFI loader\r\n");

    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = setup_gop(image);
    if (!gop) { die(L"no usable graphics output protocol"); return EFI_UNSUPPORTED; }

    /* Everything below this point draws straight into the framebuffer the
     * firmware hands us, and once boot services are gone there is no way
     * left to report a problem. So the framebuffer gets checked here, while
     * the firmware console still works, and a machine we cannot draw on
     * gets a message instead of the black screen it used to get.
     *
     * The 4 GB test is the one that matters on real hardware: PicoOS is a
     * 32-bit kernel with paging off, so a framebuffer mapped high simply
     * cannot be reached. Truncating the address to 32 bits, which is what
     * this code used to do, points the console at whatever happens to live
     * at those low bits. */
    UINT64 fb = gop->Mode->FrameBufferBase;
    UINT64 fbsize = gop->Mode->FrameBufferSize;
    EFI_GRAPHICS_PIXEL_FORMAT pf = gop->Mode->Info->PixelFormat;

    ser_puts("gop: pixel format ");
    ser_dec((UINT32)pf);
    ser_puts(" fb ");
    {
        UINT32 hi = (UINT32)(fb >> 32);
        ser_dec(hi); ser_puts(":"); ser_dec((UINT32)fb);
        ser_puts(" size "); ser_dec((UINT32)(fbsize >> 10));
        ser_puts(" KB\r\n");
    }
    if (pf != PixelRedGreenBlueReserved8BitPerColor &&
        pf != PixelBlueGreenRedReserved8BitPerColor) {
        signal_colour(200, 0, 0, 0);             /* red: unusable video */
        die(L"this firmware offers no 32-bit RGB video mode");
        return EFI_UNSUPPORTED;
    }
    if (fb == 0 || fbsize == 0) {
        signal_colour(200, 0, 0, 0);
        die(L"the firmware gave no linear framebuffer (Blt-only video)");
        return EFI_UNSUPPORTED;
    }
    UINT64 pae_cr3 = 0;
    UINT32 fb_virt = (UINT32)fb;
#ifdef LOADER_FORCE_PAE
    int fb_high = 1;                    /* test builds: exercise the PAE path */
#else
    int fb_high = (fb + fbsize > 0xFFFFFFFFULL);
#endif
    if (fb_high) {
        pae_cr3 = build_pae(fb, fbsize, &fb_virt);
        if (!pae_cr3) {
            signal_colour(200, 0, 0, 0);
            Print(L"framebuffer at 0x%lx is above 4 GB\r\n", fb);
            die(L"could not set up paging to reach that framebuffer");
            return EFI_UNSUPPORTED;
        }
        ser_puts("gop: framebuffer is high, mapped through PAE at window\r\n");
    }

    sig_fb    = (UINT32 *)(UINTN)fb;
    sig_pitch = gop->Mode->Info->PixelsPerScanLine * 4;
    sig_w     = gop->Mode->Info->HorizontalResolution;
    sig_h     = gop->Mode->Info->VerticalResolution;
    sig_bgr   = (pf == PixelBlueGreenRedReserved8BitPerColor) ? 1 : 0;
    QSIGNAL(0, 0, 200, 400000);                  /* blue: video is usable */

    void *kernel; UINTN ksize;
    EFI_STATUS st = load_kernel(image, &kernel, &ksize);
    if (EFI_ERROR(st)) {
        signal_colour(200, 0, 200, 0);           /* magenta: no kernel file */
        die(L"could not read \\picoos\\kernel.bin");
        return st;
    }
    QSIGNAL(0, 170, 0, 400000);                  /* green: kernel in memory */
    QPrint(L"kernel: %d bytes at 0x%lx\r\n", (int)ksize, (UINT64)(UINTN)kernel);

    UINTN arch_off = 0; UINT32 arch_total = 0;
    find_archive((UINT8 *)kernel, ksize, &arch_off, &arch_total);
    UINTN copy_len = arch_total ? arch_off : ksize;
    if (arch_total &&
        (UINT64)(UINTN)kernel + arch_off + arch_total > 0xFFFFFFFFULL) {
        signal_colour(200, 0, 0, 0);
        die(L"the app archive loaded above 4 GB, out of reach");
        return EFI_UNSUPPORTED;
    }
    if (arch_total)
        QPrint(L"archive: %d bytes at 0x%lx\r\n", (int)arch_total,
              (UINT64)(UINTN)kernel + arch_off);

    static bootinfo_t bi;
    bi.magic     = BOOTINFO_MAGIC;
    bi.firmware  = 1;
    bi.fb_base   = fb_virt;                 /* real address, or the PAE window */
    bi.fb_width  = gop->Mode->Info->HorizontalResolution;
    bi.fb_height = gop->Mode->Info->VerticalResolution;
    bi.fb_pitch  = gop->Mode->Info->PixelsPerScanLine * 4;
    bi.fb_bpp    = 32;
    bi.fb_bgr    = (gop->Mode->Info->PixelFormat ==
                    PixelBlueGreenRedReserved8BitPerColor) ? 1 : 0;
    find_heap(&bi.heap_base, &bi.heap_size);
    bi.archive_addr = arch_total ? (UINT32)((UINTN)kernel + arch_off) : 0;
    bi.archive_size = arch_total;
    bi.flags        = boot_flags(image);
    bi.rsdp         = find_rsdp();
    bi.native       = g_native;
    bi.mode_count   = g_mode_count;
    for (UINT32 k = 0; k < g_mode_count && k < 40; k++) bi.modes[k] = g_modes[k];

    QPrint(L"video : %dx%d @ 0x%lx\r\n", bi.fb_width, bi.fb_height,
          (UINT64)bi.fb_base);
    QPrint(L"heap  : %d KB at 0x%x\r\n", bi.heap_size / 1024, bi.heap_base);

    if (bi.heap_size < 256 * 1024) {
        signal_colour(0, 200, 200, 0);           /* cyan: no memory */
        die(L"the firmware left less than 256 KB of usable memory");
        return EFI_OUT_OF_RESOURCES;
    }

    /* On a real machine all of the above scrolls past in a fraction of a
     * second. Hold it long enough to be read, or photographed, because it
     * is the last thing the firmware can show if the handover goes wrong. */
    QPrint(L"\r\nstarting PicoOS...\r\n");
    uefi_call_wrapper(BS->Stall, 1, 1200000);      /* 1.2 seconds */

    /* ---- exit boot services; from here on the machine is ours ---- */
    UINTN map_size = 0, map_key, desc_size;
    UINT32 desc_ver;
    EFI_MEMORY_DESCRIPTOR *map = NULL;
    uefi_call_wrapper(BS->GetMemoryMap, 5, &map_size, map, &map_key,
                      &desc_size, &desc_ver);
    map_size += 8 * desc_size;
    uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, map_size, (void **)&map);

    for (int tries = 0; tries < 8; tries++) {
        UINTN sz = map_size;
        st = uefi_call_wrapper(BS->GetMemoryMap, 5, &sz, map, &map_key,
                               &desc_size, &desc_ver);
        if (EFI_ERROR(st)) break;
        st = uefi_call_wrapper(BS->ExitBootServices, 2, image, map_key);
        if (!EFI_ERROR(st)) break;
    }
    if (EFI_ERROR(st)) {
        signal_colour(200, 200, 0, 0);           /* yellow: firmware said no */
        die(L"ExitBootServices failed");
        return st;
    }

    bs_gone = 1;

    /* White means: the firmware is out of the way, the framebuffer has been
     * checked, and the next thing to touch this screen is PicoOS itself.
     * If the screen stays white, the kernel never got going. */
    QSIGNAL(255, 255, 255, 300000);

    /* the kernel may not be at 0x10000 yet if the firmware kept that page */
    if ((UINTN)kernel != KERNEL_PHYS) {
        UINT8 *d = (UINT8 *)KERNEL_PHYS, *s = (UINT8 *)kernel;
        for (UINTN i = 0; i < copy_len; i++) d[i] = s[i];
    }

    bi.heap2_base = bi.heap2_size = 0;
    for (UINTN off = 0; off < map_size; off += desc_size) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + off);
        if (d->Type != EfiConventionalMemory) continue;
        UINT64 a = d->PhysicalStart, e = a + d->NumberOfPages * 4096;
        if (a < 0x2000000) a = 0x2000000;
        if (e > 0xC0000000ULL) e = 0xC0000000ULL;   /* mapped windows start here */
        if (e <= a || e - a < 0x4000000 || e - a <= bi.heap2_size) continue;
        if (a < (UINT64)bi.heap_base + bi.heap_size && e > bi.heap_base) continue;
        bi.heap2_base = (UINT32)a;
        bi.heap2_size = (UINT32)(e - a);
    }
    enter_kernel32(KERNEL_PHYS, (UINT64)(UINTN)&bi, pae_cr3);
    return EFI_LOAD_ERROR;    /* never reached */
}
