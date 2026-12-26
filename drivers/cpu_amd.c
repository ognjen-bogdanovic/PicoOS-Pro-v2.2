/* cpu_amd.c -- AMD processor temperature and power, written for PicoOS from
 * AMD's BIOS and Kernel Developer's Guides (families 10h-16h) and the
 * Processor Programming Reference for family 17h/19h/1Ah (Ryzen, EPYC).
 *
 *   Ryzen (Zen 1..5):  Tctl from SMN register 0x59800, reached through the
 *                      root complex at PCI 00:00.0 (index 0x60, data 0x64);
 *                      package power from the RAPL MSRs C001_0299/029B.
 *   FX / Phenom / APU: Tctl from PCI 00:18.3 register 0xA4.
 * The built-in CPU driver shows no AMD temperature on its own; with this
 * driver `cpu` and This PC show "... | 54 C, 35.2 W".
 */
#include "drv.h"

static int zen;
static kdrv_pci_t root, nb3;
static u32 shift, last_e, last_ms, last_mw, have_rapl;

static int temp_c(void)
{
    u32 v, t;
    if (zen) {
        K->pci_wr(&root, 0x60, 0x00059800);
        v = K->pci_rd(&root, 0x64);
        t = (v >> 21) * 125;                       /* milli-degrees */
        if (v & (1u << 19)) t = t > 49000 ? t - 49000 : 0;   /* -49 C range */
    } else {
        v = K->pci_rd(&nb3, 0xA4);
        t = (v >> 21) * 125;
    }
    t /= 1000;
    return t > 0 && t < 125 ? (int)t : -1;
}

static int power_mw(void)
{
    unsigned v[2];
    if (!have_rapl) return -1;
    u32 now = K->ms();
    if (now - last_ms < 250) return (int)last_mw;
    if (K->msr_rd(0xC001029B, v)) return -1;
    u32 de = v[0] - last_e, dt = now - last_ms;
    last_e = v[0]; last_ms = now;
    u32 uj = shift >= 10 ? (de >> (shift - 10)) * 1000 / 1024 : de * 1000;
    last_mw = dt ? uj / dt : 0;
    return (int)last_mw;
}

int drv_main(char *st, int max)
{
    unsigned r[4], v[2];
    K->cpuid(0, 0, r);
    if (r[1] != 0x68747541 || r[3] != 0x69746e65) { d_cat(st, max, "not an AMD processor"); return 0; }
    K->cpuid(1, 0, r);
    u32 fam = (r[0] >> 8) & 0xF;
    if (fam == 0xF) fam += (r[0] >> 20) & 0xFF;
    if (fam < 0x10) { d_cat(st, max, "AMD processor older than family 10h"); return 0; }
    zen = fam >= 0x17;
    kdrv_pci_t p; unsigned cls; int found = 0;
    for (int i = 0; K->pci_next(i, &p, &cls); i++) {
        if (p.vendor != 0x1022) continue;
        if (zen && p.bus == 0 && p.dev == 0 && p.fn == 0) { root = p; found = 1; }
        if (!zen && p.bus == 0 && p.dev == 0x18 && p.fn == 3) { nb3 = p; found = 1; }
    }
    if (!found) { d_cat(st, max, "AMD chipset registers not found (virtual machine?)"); return 0; }
    int t = temp_c();
    if (zen && !K->msr_rd(0xC0010299, v)) {
        shift = (v[0] >> 8) & 0x1F;
        if (!K->msr_rd(0xC001029B, v)) { have_rapl = 1; last_e = v[0]; last_ms = K->ms(); }
    }
    if (t < 0 && !have_rapl) { d_cat(st, max, "no AMD sensor answered"); return 0; }
    if (have_rapl) K->delay(300);
    int mw = power_mw();
    K->cpu_sensor(zen ? "AMD Zen SMN" : "AMD K10", t >= 0 ? temp_c : 0, have_rapl ? power_mw : 0);
    d_cat(st, max, zen ? "Ryzen " : "AMD ");
    if (t >= 0) { d_num(st, max, (u32)t); d_cat(st, max, " C"); }
    if (mw > 0) { d_cat(st, max, t >= 0 ? ", " : ""); d_num(st, max, (u32)mw / 1000); d_cat(st, max, "."); d_num(st, max, (u32)mw % 1000 / 100); d_cat(st, max, " W"); }
    return 1;
}
