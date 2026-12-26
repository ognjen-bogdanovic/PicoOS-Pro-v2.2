/* pci_dump(): run it on fake data under AddressSanitizer */
#include "pico.h"
#include <assert.h>
/* ---- fake PCI ---- */
static int bus_count = 2; static u8 bus_list[2] = {0, 5};
static void pci_scan(void) {}
static inline char *utoa(u32 v, char *b, int base){ const char *h="0123456789abcdef"; char t[34]; int n=0; if(!v) t[n++]='0'; while(v){ t[n++]=h[v%(u32)base]; v/=(u32)base; } int k=0; while(n) b[k++]=t[--n]; b[k]=0; return b; }
static u32 pci_read32(int bus, int dev, int fn, u8 off) {
    if (bus == 0 && dev == 0x15 && fn < 2) {
        if (off == 0) return 0x51e88086u + fn;          /* vendor 8086, device 51e8+ */
        if (off == 8) return 0x11800000u;               /* class 11.80.00 */
        if (off == 0x10) return 0x4010000004u;           /* truncated: only low 32 bits matter */
        return 0;
    }
    if (bus == 5 && dev == 0 && fn == 0) { if (off == 0) return 0x0033808Fu; if (off == 8) return 0x0c033000u; return 0xFEDC0000u; }
    if (off == 0) return 0xFFFFFFFFu;
    return 0;
}
/* pull pci_dump() straight out of the kernel source */
#include "pci_dump_extract.h"
static int lines;
static void out(const char *l) { assert(strlen(l) < 100); printf("%s\n", l); lines++; }
int main(void)
{
    pci_dump(out);
    assert(lines >= 2);
    printf("diag tests passed\n");
    return 0;
}
