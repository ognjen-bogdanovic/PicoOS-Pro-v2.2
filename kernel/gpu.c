/* gpu.c -- which graphics card is this, and what does PicoOS do with it?
 *
 * PicoOS draws through the linear framebuffer the firmware sets up (UEFI GOP
 * or VESA BIOS) at the monitor's native resolution; it does not run vendor
 * drivers. What the card offers besides the picture is sound: every NVIDIA
 * card since about 2010 (a GTX 1080 included), and AMD and Intel graphics,
 * carry an HD Audio controller for HDMI and DisplayPort, driven by hda.c.
 *
 * gpu_report() writes a short text that main.c stores as gpuinfo.txt and
 * This PC shows:
 *   line 1  the card ("NVIDIA GeForce GTX 1080 (10de:1b80)")
 *   line 2  how the picture is made
 *   line 3  HDMI/DisplayPort sound through the card
 */
#include "pico.h"
#include "audio.h"

u32 fb_write_mbs;                   /* measured by main.c fb_speed_report() */

static const struct { u16 vendor, device; const char *name; } known[] = {
    /* NVIDIA Pascal */
    { 0x10DE, 0x1B80, "NVIDIA GeForce GTX 1080" },
    { 0x10DE, 0x1B06, "NVIDIA GeForce GTX 1080 Ti" },
    { 0x10DE, 0x1B81, "NVIDIA GeForce GTX 1070" },
    { 0x10DE, 0x1B82, "NVIDIA GeForce GTX 1070 Ti" },
    { 0x10DE, 0x1C03, "NVIDIA GeForce GTX 1060 6GB" },
    { 0x10DE, 0x1C02, "NVIDIA GeForce GTX 1060 3GB" },
    { 0x10DE, 0x1C82, "NVIDIA GeForce GTX 1050 Ti" },
    { 0x10DE, 0x1C81, "NVIDIA GeForce GTX 1050" },
    { 0x10DE, 0x1B00, "NVIDIA TITAN X (Pascal)" },
    /* NVIDIA Maxwell / Turing / Ampere / Ada */
    { 0x10DE, 0x13C0, "NVIDIA GeForce GTX 980" },
    { 0x10DE, 0x13C2, "NVIDIA GeForce GTX 970" },
    { 0x10DE, 0x1380, "NVIDIA GeForce GTX 750 Ti" },
    { 0x10DE, 0x1F82, "NVIDIA GeForce GTX 1650" },
    { 0x10DE, 0x2184, "NVIDIA GeForce GTX 1660" },
    { 0x10DE, 0x2182, "NVIDIA GeForce GTX 1660 Ti" },
    { 0x10DE, 0x21C4, "NVIDIA GeForce GTX 1660 SUPER" },
    { 0x10DE, 0x1F08, "NVIDIA GeForce RTX 2060" },
    { 0x10DE, 0x1F02, "NVIDIA GeForce RTX 2070" },
    { 0x10DE, 0x1E82, "NVIDIA GeForce RTX 2080" },
    { 0x10DE, 0x2504, "NVIDIA GeForce RTX 3060" },
    { 0x10DE, 0x2484, "NVIDIA GeForce RTX 3070" },
    { 0x10DE, 0x2206, "NVIDIA GeForce RTX 3080" },
    { 0x10DE, 0x2204, "NVIDIA GeForce RTX 3090" },
    { 0x10DE, 0x2882, "NVIDIA GeForce RTX 4060" },
    { 0x10DE, 0x2786, "NVIDIA GeForce RTX 4070" },
    { 0x10DE, 0x2684, "NVIDIA GeForce RTX 4090" },
    /* virtual machines */
    { 0x1234, 0x1111, "QEMU/Bochs standard VGA" },
    { 0x15AD, 0x0405, "VMware SVGA II" },
    { 0x80EE, 0xBEEF, "VirtualBox graphics" },
    { 0x1AF4, 0x1050, "virtio GPU" },
    { 0x1B36, 0x0100, "QXL graphics" },
};

static void hex4(char *out, u16 v)
{
    static const char h[] = "0123456789abcdef";
    for (int i = 0; i < 4; i++) out[i] = h[(v >> (12 - 4 * i)) & 15];
    out[4] = 0;
}

static void add(char *out, int size, const char *s) { strncat(out, s, (u32)size); }

static void add_num(char *out, int size, u32 v)
{
    char t[12];
    itoa((int)v, t, 10);
    add(out, size, t);
}

static const char *vendor_name(u16 v)
{
    switch (v) {
    case 0x10DE: return "NVIDIA";
    case 0x1002: return "AMD Radeon";
    case 0x8086: return "Intel";
    default:     return 0;
    }
}

void gpu_report(char *out, int size)
{
    out[0] = 0;
    pci_dev_t g;
    int found = 0;
    /* prefer a real card over an on-board/virtual one when there are two */
    for (int i = 0; i < 4; i++) {
        pci_dev_t d;
        if (!pci_find_class(0x03, 0x00, 0xFF, i, &d)) break;
        if (!found || d.vendor == 0x10DE || d.vendor == 0x1002) { g = d; found = 1; }
    }
    if (!found) {
        add(out, size, "no PCI graphics card found\n");
    } else {
        const char *name = 0;
        for (u32 i = 0; i < sizeof known / sizeof known[0]; i++)
            if (known[i].vendor == g.vendor && known[i].device == g.device) { name = known[i].name; break; }
        char v[5], d[5];
        hex4(v, g.vendor); hex4(d, g.device);
        if (name) add(out, size, name);
        else if (vendor_name(g.vendor)) { add(out, size, vendor_name(g.vendor)); add(out, size, " graphics"); }
        else add(out, size, "Graphics card");
        add(out, size, " ("); add(out, size, v); add(out, size, ":"); add(out, size, d); add(out, size, ")\n");
    }

    bootinfo_t *bi = bootinfo();
    if (bi && bi->fb_base) {
        add(out, size, "Picture: ");
        add_num(out, size, bi->fb_width); add(out, size, "x"); add_num(out, size, bi->fb_height);
        add(out, size, bi->firmware == FW_UEFI ? " via UEFI GOP framebuffer" : " via VESA BIOS framebuffer");
        if (fb_write_mbs) { add(out, size, ", "); add_num(out, size, fb_write_mbs); add(out, size, " MB/s"); }
        add(out, size, "\n");
    } else {
        add(out, size, "Picture: text mode\n");
    }

    int total = hda_output_total(), on_card = 0, card_vendor = found ? g.vendor : 0, digital = 0;
    const char *monitor = "";
    for (int i = 0; i < total; i++) {
        if (!hda_output_digital(i)) continue;
        digital++;
        if (card_vendor && hda_output_vendor(i) == card_vendor && card_vendor != 0x8086) on_card++;
        if (!monitor[0] && hda_output_monitor(i)[0]) monitor = hda_output_monitor(i);
    }
    add(out, size, "HDMI/DP sound: ");
    if (on_card) {
        add_num(out, size, (u32)on_card); add(out, size, " output(s) on the graphics card");
    } else if (digital) {
        add_num(out, size, (u32)digital); add(out, size, " HDMI/DP output(s)");
    } else if (found && g.vendor == 0x10DE) {
        add(out, size, "audio function of the card not found");
    } else {
        add(out, size, "none found");
    }
    if (monitor[0]) { add(out, size, ", monitor "); add(out, size, monitor); }
    add(out, size, "\n");
}
