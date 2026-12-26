/* nh_pe.c -- maps a 32-bit PE kernel driver (.sys) into memory.
 *
 * Written from the PE/COFF specification: headers, sections, base
 * relocations, the import table bound against NVHost's own NT functions,
 * and the /GS security cookie that the Windows loader would normally
 * seed (a driver refuses to start when it still holds the default value).
 */
#include "nh.h"

#define RD16(p) (*(const u16 *)(p))
#define RD32(p) (*(const u32 *)(p))

static int fail(char *err, int emax, const char *m) { nh_strcpy0(err, m, (u32)emax); return -1; }

int nh_pe_load(const u8 *f, u32 len, nh_image_t *img, char *err, int emax)
{
    nh_memset(img, 0, sizeof *img);
    if (len < 0x200 || f[0] != 'M' || f[1] != 'Z') return fail(err, emax, "not an MZ executable");
    u32 pe = RD32(f + 0x3C);
    if (pe + 0xF8 > len || RD32(f + pe) != 0x00004550) return fail(err, emax, "no PE header");
    u16 machine = RD16(f + pe + 4);
    if (machine == 0x8664) return fail(err, emax, "this is a 64-bit driver; NVHost runs the 32-bit (x86) GeForce driver");
    if (machine != 0x14C) return fail(err, emax, "not an x86 driver");
    u16 nsec = RD16(f + pe + 6);
    u16 optsz = RD16(f + pe + 20);
    const u8 *opt = f + pe + 24;
    if (RD16(opt) != 0x10B) return fail(err, emax, "unexpected optional header");
    img->timestamp = RD32(f + pe + 8);
    u32 entry   = RD32(opt + 16);
    u32 pref    = RD32(opt + 28);
    u32 salign  = RD32(opt + 32);
    u32 sizeimg = RD32(opt + 56);
    u32 sizehdr = RD32(opt + 60);
    u16 subsys  = RD16(opt + 68);
    u32 ndirs   = RD32(opt + 92);
    const u8 *dir = opt + 96;
    if (subsys != 1) nh_log("  [warn] subsystem %u (a driver is 1)", subsys);
    if (sizeimg > 64u * 1024 * 1024) return fail(err, emax, "image too large");
    if (salign < 0x1000) salign = 0x1000;

    u8 *base = nh_alloc_aligned(sizeimg, 0x10000);
    if (!base) return fail(err, emax, "not enough memory for the driver image");
    nh_memcpy(base, f, sizehdr < len ? sizehdr : len);

    const u8 *sh = opt + optsz;
    for (int i = 0; i < nsec; i++, sh += 40) {
        u32 vsize = RD32(sh + 8), va = RD32(sh + 12), rsize = RD32(sh + 16), roff = RD32(sh + 20);
        if (va + (vsize > rsize ? vsize : rsize) > sizeimg + salign) { nh_free_aligned(base); return fail(err, emax, "section outside the image"); }
        u32 n = rsize < vsize || !vsize ? rsize : vsize;
        if (roff + n > len) n = roff < len ? len - roff : 0;
        if (n) nh_memcpy(base + va, f + roff, n);
    }
    img->base = base; img->size = sizeimg; img->entry = (u32)base + entry;

    /* base relocations: only HIGHLOW (3) and padding (0) occur in x86 */
    u32 delta = (u32)base - pref;
    if (ndirs > 5 && RD32(dir + 5 * 8) && delta) {
        u32 rva = RD32(dir + 5 * 8), sz = RD32(dir + 5 * 8 + 4), done = 0;
        while (done + 8 <= sz) {
            u32 page = RD32(base + rva + done), bsz = RD32(base + rva + done + 4);
            if (bsz < 8) break;
            const u16 *e = (const u16 *)(base + rva + done + 8);
            for (u32 k = 0; k < (bsz - 8) / 2; k++) {
                u32 t = e[k] >> 12, o = e[k] & 0xFFF;
                if (t == 3) *(u32 *)(base + page + o) += delta;
                else if (t != 0) { nh_free_aligned(base); return fail(err, emax, "unknown relocation type"); }
            }
            done += bsz;
        }
    }

    /* imports */
    if (ndirs > 1 && RD32(dir + 8)) {
        const u8 *d = base + RD32(dir + 8);
        for (; RD32(d + 12); d += 20) {
            const char *mod = (const char *)base + RD32(d + 12);
            u32 *ilt = (u32 *)(base + (RD32(d) ? RD32(d) : RD32(d + 16)));
            u32 *iat = (u32 *)(base + RD32(d + 16));
            for (; *ilt; ilt++, iat++) {
                char nm[80];
                if (*ilt & 0x80000000u) nh_snprintf(nm, sizeof nm, "#%u", *ilt & 0xFFFF);
                else nh_strcpy0(nm, (const char *)base + *ilt + 2, sizeof nm);
                int stub = 0;
                void *fn = nh_nt_lookup(mod, nm, &stub);
                img->imports++;
                if (stub) img->missing++; else img->resolved++;
                *iat = (u32)fn;
            }
        }
    }

    /* /GS cookie (load config +0x3C on x86) */
    if (ndirs > 10 && RD32(dir + 10 * 8)) {
        const u8 *lcfg = base + RD32(dir + 10 * 8);
        u32 lsz = RD32(lcfg);
        if (lsz >= 0x40) {
            u32 cva = RD32(lcfg + 0x3C);
            if (cva >= (u32)base && cva < (u32)base + sizeimg) {
                u32 c = plat_ms() * 2654435761u ^ (u32)base ^ 0x5A17C0DEu;
                if (c == 0xBB40E64Eu || !(c & 0xFFFF0000u)) c = 0x2F9A61C3u;
                *(u32 *)cva = c;
            }
        }
    }
    return 0;
}

void *nh_pe_export(nh_image_t *img, const char *name)
{
    const u8 *b = img->base;
    u32 pe = RD32(b + 0x3C);
    const u8 *dir = b + pe + 24 + 96;
    u32 rva = RD32(dir);
    if (!rva) return NULL;
    const u8 *e = b + rva;
    u32 nnames = RD32(e + 24);
    const u32 *names = (const u32 *)(b + RD32(e + 32));
    const u16 *ords = (const u16 *)(b + RD32(e + 36));
    const u32 *fns = (const u32 *)(b + RD32(e + 28));
    for (u32 i = 0; i < nnames; i++)
        if (!nh_strcmp((const char *)b + names[i], name)) return (void *)(b + fns[ords[i]]);
    return NULL;
}
