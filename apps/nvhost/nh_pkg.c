/* nh_pkg.c -- getting nvlddmkm.sys out of what the user downloaded.
 *
 * Accepted: NVIDIA's driver package itself (the .exe: a program stub
 * followed by a 7z archive), the packed driver file nvlddmkm.sy_ (SZDD),
 * or an already unpacked nvlddmkm.sys.  Nothing of NVIDIA's is shipped
 * with PicoOS; the user brings the package, as with any program.
 */
#include "nh.h"

static int file_src(void *ctx, u32 off, void *buf, u32 len)
{
    const char *name = ctx;
    return plat_read_at(name, off, buf, len);
}

int nh_load_driver(const char *file, u8 **out, u32 *outlen, char *err, int emax)
{
    u32 sz;
    u8 head[64];
    if (plat_file_size(file, &sz) < 0 || sz < 64) { nh_snprintf(err, emax, "cannot open %s", file); return -1; }
    if (plat_read_at(file, 0, head, 64) != 64) { nh_snprintf(err, emax, "cannot read %s", file); return -1; }
    u8 *packed = NULL; u32 plen = 0;
    if (head[0] == 'M' && head[1] == 'Z') {
        /* a driver (.sys) or the package (.exe)? A driver is small and
         * native; the package is hundreds of MB with an archive inside. */
        if (sz < (40u << 20)) {
            u8 *d = plat_alloc(sz);
            if (!d || plat_read_at(file, 0, d, sz) != (int)sz) { nh_snprintf(err, emax, "cannot read %s", file); return -1; }
            u32 pe = d[0x3C] | d[0x3D] << 8 | d[0x3E] << 16 | (u32)d[0x3F] << 24;
            if (pe + 0x60 < sz && d[pe + 0x5C] == 1) {   /* subsystem NATIVE: a driver */
                nh_log("  %s: an unpacked driver, %u bytes", file, sz);
                *out = d; *outlen = sz; return 0;
            }
            plat_free(d);
        }
        nh_log("  %s: a driver package (%u MB); looking for the display driver inside", file, sz >> 20);
        if (nh_7z_extract(file_src, (void *)file, sz, "Display.Driver/nvlddmkm.sy_", &packed, &plen, err, emax) < 0) return -1;
    } else if (nh_szdd_size(head, 64) > 0) {
        packed = plat_alloc(sz);
        if (!packed || plat_read_at(file, 0, packed, sz) != (int)sz) { nh_snprintf(err, emax, "cannot read %s", file); return -1; }
        plen = sz;
    } else {
        nh_snprintf(err, emax, "%s is not an NVIDIA driver or driver package", file);
        return -1;
    }
    int un = nh_szdd_size(packed, plen);
    if (un <= 0) { nh_snprintf(err, emax, "the packed driver file is damaged"); return -1; }
    u8 *d = plat_alloc((u32)un);
    if (!d) { nh_snprintf(err, emax, "out of memory"); return -1; }
    if (nh_szdd_unpack(packed, plen, d, (u32)un) != un) { nh_snprintf(err, emax, "the packed driver file is damaged"); return -1; }
    plat_free(packed);
    nh_log("  nvlddmkm.sys unpacked: %u bytes, checksum %08x", (u32)un, nh_crc32(d, (u32)un));
    *out = d; *outlen = (u32)un;
    return 0;
}
