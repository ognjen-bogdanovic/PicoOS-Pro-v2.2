/* drv.h -- what every PicoOS downloadable driver includes.
 * Only the kernel's types are used, never its functions: everything goes
 * through the kdrv_api_t table K (include/kdrv.h). */
#ifndef DRV_H
#define DRV_H
#include "pico.h"
#include "net.h"
#include "block.h"
#include "kdrv.h"

extern const kdrv_api_t *K;
int drv_main(char *status, int max);

static inline u32  rd32(volatile void *b, u32 off) { return *(volatile u32 *)((u8 *)b + off); }
static inline void wr32(volatile void *b, u32 off, u32 v) { *(volatile u32 *)((u8 *)b + off) = v; }
#define barrier() __asm__ volatile("" ::: "memory")

/* tiny text helpers for the status line */
static inline int d_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static inline void d_cat(char *o, int max, const char *s)
{
    int n = d_len(o);
    while (*s && n < max - 1) o[n++] = *s++;
    o[n] = 0;
}
static inline void d_num(char *o, int max, u32 v)
{
    char t[12]; int i = 11; t[i] = 0;
    do { t[--i] = (char)('0' + v % 10); v /= 10; } while (v && i);
    d_cat(o, max, t + i);
}
static inline void d_hex(char *o, int max, u32 v, int digits)
{
    static const char h[] = "0123456789abcdef";
    char t[9]; int i;
    for (i = 0; i < digits && i < 8; i++) t[i] = h[(v >> ((digits - 1 - i) * 4)) & 15];
    t[i] = 0;
    d_cat(o, max, t);
}

/* find the n-th PCI function matching one of ids[] ("vendor<<16|device"), 0 terminated */
static inline int d_find(const u32 *ids, int nth, kdrv_pci_t *out)
{
    kdrv_pci_t p; unsigned cls;
    for (int i = 0; K->pci_next(i, &p, &cls); i++)
        for (int k = 0; ids[k]; k++)
            if (ids[k] == ((u32)p.vendor << 16 | p.device)) { if (nth-- == 0) { *out = p; return 1; } }
    return 0;
}
static inline int d_find_class(u32 cls24, int nth, kdrv_pci_t *out)
{
    kdrv_pci_t p; unsigned cls;
    for (int i = 0; K->pci_next(i, &p, &cls); i++)
        if ((cls >> 8) == cls24) { if (nth-- == 0) { *out = p; return 1; } }
    return 0;
}
#endif
