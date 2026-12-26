/* pstore.c -- verified, power-fail-tolerant persistent files on a raw USB area.
 *
 * Two slots alternate on every commit.  New payload sectors are written before
 * the new slot header.  A slot is visible only when its header CRC, payload CRC
 * and complete archive all validate.  Consequently an interrupted write leaves
 * the preceding slot usable.  A commit succeeds only after the new slot has
 * been read back from the block device and checked again.
 */
#include "pico.h"
#include "pstore.h"
#include "dstore.h"

#define SLOT_MAGIC "PFSLOT1"
#define ARCH_MAGIC "PFS1"
#define SLOT_VERSION 1u
#define IO_SECTORS 128u

static block_dev_t *active_dev;
static int active_slot = -1;
static int ready;
static int busy;
static int batch_depth;
static u32 generation;
static u32 used_bytes;

static u32 rd32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static void wr32(u8 *p, u32 v)
{
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static void wr16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

static u32 crc_step(u32 crc, const u8 *p, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}
static u32 crc_buf(const u8 *p, u32 n) { return crc_step(0xFFFFFFFFu, p, n) ^ 0xFFFFFFFFu; }
/* First sector of the persistence area on the active device: either the
 * fixed raw area of the USB image (PSTORE_LBA) or the sectors of the file
 * PICOOS/PERSIST.BIN found on a FAT16/FAT32 or ISO9660 stick. */
static u32 base_lba = PSTORE_LBA;
static int base_is_file;
static u32 slot_lba(int slot) { return base_lba + (u32)slot * PSTORE_SLOT_SECTORS; }

/* ---- PICOOS/PERSIST.BIN locator (read-only filesystem parsing) -------- */
#define PERSIST_BYTES (PSTORE_TOTAL_SECTORS * 512u)
static u8 lsec[512];
static u8 liso[2048];
static u8 lfat[512];
static u32 lfat_lba;
static u32 rd16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }
static int up(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

typedef struct {
    block_dev_t *d;
    u32 spc, fat_lba, data_lba, root_lba, root_secs, root_clus, nclus;
    int fat32;
} fatvol_t;

static int fat_mount(block_dev_t *d, u32 part, fatvol_t *f)
{
    if (part >= d->sector_count || block_read(d, part, 1, lsec) < 0) return -1;
    if (lsec[510] != 0x55 || lsec[511] != 0xAA) return -1;
    if (rd16(lsec + 11) != 512) return -1;
    u32 spc = lsec[13], res = rd16(lsec + 14), nf = lsec[16];
    u32 rootent = rd16(lsec + 17);
    u32 tot = rd16(lsec + 19) ? rd16(lsec + 19) : rd32(lsec + 32);
    u32 fsz = rd16(lsec + 22) ? rd16(lsec + 22) : rd32(lsec + 36);
    if (!spc || (spc & (spc - 1)) || !res || nf < 1 || nf > 2 || !fsz || !tot) return -1;
    u32 rs = (rootent * 32u + 511u) / 512u;
    u32 meta = res + nf * fsz + rs;
    if (meta >= tot) return -1;
    f->d = d; f->spc = spc;
    f->fat_lba = part + res;
    f->root_lba = part + res + nf * fsz;
    f->root_secs = rs;
    f->data_lba = part + meta;
    f->nclus = (tot - meta) / spc;
    if (f->nclus < 4085) return -1;                 /* FAT12: not supported */
    f->fat32 = f->nclus >= 65525;
    f->root_clus = f->fat32 ? rd32(lsec + 44) : 0;
    lfat_lba = 0xFFFFFFFFu;
    return 0;
}

static u32 fat_next(fatvol_t *f, u32 c)
{
    u32 off = f->fat32 ? c * 4u : c * 2u;
    u32 lba = f->fat_lba + off / 512u;
    if (lba != lfat_lba) {
        if (block_read(f->d, lba, 1, lfat) < 0) return 0x0FFFFFFFu;
        lfat_lba = lba;
    }
    if (f->fat32) return rd32(lfat + off % 512u) & 0x0FFFFFFFu;
    u32 v = rd16(lfat + off % 512u);
    return v >= 0xFFF8u ? 0x0FFFFFFFu : v;
}

/* 1 = found, 0 = keep looking, -1 = end of directory / error */
static int fat_scan(fatvol_t *f, u32 lba, u32 n, const char *n11,
                    u32 *clus, u32 *size, u8 *attr)
{
    for (u32 s = 0; s < n; s++) {
        if (block_read(f->d, lba + s, 1, lsec) < 0) return -1;
        for (int o = 0; o < 512; o += 32) {
            u8 *e = lsec + o;
            if (e[0] == 0) return -1;
            if (e[0] == 0xE5 || (e[11] & 0x0F) == 0x0F || (e[11] & 0x08)) continue;
            int eq = 1;
            for (int i = 0; i < 11 && eq; i++) if (up(e[i]) != n11[i]) eq = 0;
            if (!eq) continue;
            *clus = (f->fat32 ? (rd16(e + 20) << 16) : 0) | rd16(e + 26);
            *size = rd32(e + 28);
            *attr = e[11];
            return 1;
        }
    }
    return 0;
}

static int fat_find(fatvol_t *f, u32 dir, const char *n11, u32 *clus, u32 *size, u8 *attr)
{
    if (!dir) return fat_scan(f, f->root_lba, f->root_secs, n11, clus, size, attr) == 1 ? 0 : -1;
    for (u32 guard = 0; dir >= 2 && dir < f->nclus + 2 && guard < 65536u; guard++) {
        int r = fat_scan(f, f->data_lba + (dir - 2) * f->spc, f->spc, n11, clus, size, attr);
        if (r == 1) return 0;
        if (r < 0) return -1;
        dir = fat_next(f, dir);
    }
    return -1;
}

static u32 fat_part_found = 0xFFFFFFFFu;   /* FAT volume holding PERSIST.BIN */

static int fat_locate(block_dev_t *d, u32 part, u32 *base)
{
    fatvol_t f;
    u32 c, sz; u8 at;
    if (fat_mount(d, part, &f) < 0) return -1;
    if (fat_find(&f, f.root_clus, "PICOOS     ", &c, &sz, &at) < 0 || !(at & 0x10)) return -1;
    if (fat_find(&f, c, "PERSIST BIN", &c, &sz, &at) < 0 || (at & 0x10)) return -1;
    if (sz < PERSIST_BYTES || c < 2 || c >= f.nclus + 2) return -1;
    /* the slots are addressed as raw sectors, so the file must be one run */
    u32 need = (PERSIST_BYTES + f.spc * 512u - 1u) / (f.spc * 512u);
    for (u32 i = 1, cur = c; i < need; i++, cur++)
        if (fat_next(&f, cur) != cur + 1) {
            serial_write("PSTORE: PERSIST.BIN is fragmented\n");
            return -1;
        }
    *base = f.data_lba + (c - 2) * f.spc;
    if (*base + PSTORE_TOTAL_SECTORS > d->sector_count) return -1;
    fat_part_found = part;
    return 0;
}

static int iso_read(block_dev_t *d, u32 sec2k) { return block_read(d, sec2k * 4u, 4, liso); }

static int iso_find(block_dev_t *d, u32 ext, u32 len, const char *name, int want_dir,
                    u32 *oext, u32 *olen)
{
    u32 nl = (u32)strlen(name);
    for (u32 s = 0; s < (len + 2047u) / 2048u && s < 64; s++) {
        if (iso_read(d, ext + s) < 0) return -1;
        for (u32 o = 0; o + 34 <= 2048;) {
            u32 rl = liso[o];
            if (!rl) break;
            if (o + rl > 2048) break;
            u32 fl = liso[o + 32];
            const u8 *n = liso + o + 33;
            int eq = fl >= nl && (fl == nl || n[nl] == ';');
            for (u32 i = 0; i < nl && eq; i++) if (up(n[i]) != name[i]) eq = 0;
            if (eq && (((liso[o + 25] & 2) != 0) == want_dir)) {
                *oext = rd32(liso + o + 2);
                *olen = rd32(liso + o + 10);
                return 0;
            }
            o += rl;
        }
    }
    return -1;
}

static int iso_locate(block_dev_t *d, u32 *base)
{
    u32 e, l;
    if (d->sector_count < 80 || iso_read(d, 16) < 0) return -1;
    if (liso[0] != 1 || memcmp(liso + 1, "CD001", 5)) return -1;
    e = rd32(liso + 156 + 2); l = rd32(liso + 156 + 10);
    if (iso_find(d, e, l, "PICOOS", 1, &e, &l) < 0) return -1;
    if (iso_find(d, e, l, "PERSIST.BIN", 0, &e, &l) < 0) return -1;
    if (l < PERSIST_BYTES) return -1;
    *base = e * 4u;
    return *base + PSTORE_TOTAL_SECTORS <= d->sector_count ? 0 : -1;
}

static int locate_persist_file(block_dev_t *d, u32 *base)
{
    if (!d || d->sector_size != 512 || block_read(d, 0, 1, lsec) < 0) return -1;
    u8 mbr[512];
    memcpy(mbr, lsec, 512);
    /* stick formatted without a partition table */
    if (fat_locate(d, 0, base) == 0) return 0;
    if (mbr[510] == 0x55 && mbr[511] == 0xAA) {
        int gpt = 0;
        for (int i = 0; i < 4; i++) {
            const u8 *pe = mbr + 446 + i * 16;
            u32 start = rd32(pe + 8);
            if (pe[4] == 0xEE) gpt = 1;
            else if (pe[4] && start && fat_locate(d, start, base) == 0) return 0;
        }
        if (gpt && block_read(d, 1, 1, lsec) == 0 && !memcmp(lsec, "EFI PART", 8)) {
            u32 elba = rd32(lsec + 72), cnt = rd32(lsec + 80), esz = rd32(lsec + 84);
            if (esz >= 128 && esz <= 512 && !(512 % esz)) {
                if (cnt > 32) cnt = 32;
                u32 per = 512 / esz;
                for (u32 i = 0; i < cnt; i++) {
                    if (block_read(d, elba + i / per, 1, lsec) < 0) break;
                    const u8 *pe = lsec + (i % per) * esz;
                    u32 start = rd32(pe + 32);
                    int used = 0;
                    for (int k = 0; k < 16; k++) if (pe[k]) used = 1;
                    if (used && start && fat_locate(d, start, base) == 0) return 0;
                }
            }
        }
    }
    /* an ISO written raw (dd / Rufus DD mode): files are contiguous */
    return iso_locate(d, base);
}

/* ---- \picoos\display.txt: the resolution choice ----------------------
 * The UEFI loader sets the video mode before the kernel runs, so the
 * choice has to live where the loader can read it: a small text file on
 * the FAT partition it was started from.  Every PicoOS image ships it
 * preallocated (64 bytes, "auto" padded with spaces), and saving a choice
 * overwrites those bytes in place.  The directory entry, the FAT and the
 * file size are never changed, so no filesystem structure is written. */
static int disp_at(block_dev_t *d, u32 part, u32 *lba, u32 *size)
{
    fatvol_t f;
    u32 c, sz; u8 at;
    if (fat_mount(d, part, &f) < 0) return -1;
    if (fat_find(&f, f.root_clus, "PICOOS     ", &c, &sz, &at) < 0 || !(at & 0x10)) return -1;
    if (fat_find(&f, c, "DISPLAY TXT", &c, &sz, &at) < 0 || (at & 0x10)) return -1;
    if (sz < 1 || c < 2 || c >= f.nclus + 2) return -1;
    *lba = f.data_lba + (c - 2) * f.spc;
    *size = sz;
    return *lba < d->sector_count ? 0 : -1;
}

static int disp_find(block_dev_t *d, u32 *lba, u32 *size)
{
    if (!d || !d->online || d->sector_size != 512 || block_read(d, 0, 1, lsec) < 0) return -1;
    u8 mbr[512];
    memcpy(mbr, lsec, 512);
    if (disp_at(d, 0, lba, size) == 0) return 0;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return -1;
    int gpt = 0;
    for (int i = 0; i < 4; i++) {
        const u8 *pe = mbr + 446 + i * 16;
        u32 start = rd32(pe + 8);
        if (pe[4] == 0xEE) gpt = 1;
        else if (pe[4] && start && disp_at(d, start, lba, size) == 0) return 0;
    }
    if (gpt && block_read(d, 1, 1, lsec) == 0 && !memcmp(lsec, "EFI PART", 8)) {
        u32 elba = rd32(lsec + 72), cnt = rd32(lsec + 80), esz = rd32(lsec + 84);
        if (esz >= 128 && esz <= 512 && !(512 % esz)) {
            if (cnt > 32) cnt = 32;
            u32 per = 512 / esz;
            for (u32 i = 0; i < cnt; i++) {
                if (block_read(d, elba + i / per, 1, lsec) < 0) break;
                const u8 *pe = lsec + (i % per) * esz;
                u32 start = rd32(pe + 32);
                int used = 0;
                for (int k = 0; k < 16; k++) if (pe[k]) used = 1;
                if (used && start && disp_at(d, start, lba, size) == 0) return 0;
            }
        }
    }
    return -1;
}

/* write = 0: read the file into buf (NUL-terminated).  write = 1: put the
 * text in buf at the start of the file, the rest of it spaces.  0 = done. */
int pstore_display_rw(char *buf, int max, int write)
{
    static u8 sec[512];
    block_dev_t *order[9];
    int n = 0;
    if (pstore_available()) order[n++] = active_dev;     /* the boot stick first */
    for (int i = 0; i < block_count() && n < 9; i++)
        if (block_at(i) != active_dev || !pstore_available()) order[n++] = block_at(i);
    for (int k = 0; k < n; k++) {
        u32 lba, size;
        block_dev_t *d = order[k];
        if (disp_find(d, &lba, &size) < 0) continue;
        if (block_read(d, lba, 1, sec) < 0) continue;
        u32 len = size < 512 ? size : 512;
        if (!write) {
            u32 m = len < (u32)max - 1 ? len : (u32)max - 1;
            for (u32 i = 0; i < m; i++) buf[i] = (char)sec[i];
            buf[m] = 0;
            return 0;
        }
        u32 tl = (u32)strlen(buf);
        if (tl > len) return -2;                         /* the file is too small */
        for (u32 i = 0; i < len; i++) sec[i] = i < tl ? (u8)buf[i] : ' ';
        if (len >= tl + 2) { sec[len - 2] = '\r'; sec[len - 1] = '\n'; }
        if (block_write(d, lba, 1, sec) < 0) return -3;
        static u8 chk[512];
        if (block_read(d, lba, 1, chk) < 0 || memcmp(chk, sec, 512)) return -3;
        return 0;
    }
    return -1;                                           /* no display.txt anywhere */
}

typedef struct {
    u32 generation, payload_len, payload_crc;
} slot_meta_t;

static int archive_valid(const u8 *p, u32 len)
{
    if (len < 8 || memcmp(p, ARCH_MAGIC, 4)) return 0;
    u32 count = rd32(p + 4);
    if (count > FS_MAXFILES) return 0;
    u32 at = 8;
    for (u32 i = 0; i < count; i++) {
        if (at > len || len - at < 8) return 0;
        u32 nl = (u32)p[at] | ((u32)p[at + 1] << 8);
        u32 size = rd32(p + at + 4);
        at += 8;
        if (!nl || nl >= FS_NAMELEN || at > len || nl > len - at) return 0;
        at += nl;
        if (at > len || size > len - at) return 0;
        at += size;
    }
    return at == len;
}

/* Read and fully authenticate one slot.  The returned buffer has sector
 * padding and must be freed by the caller. */
static int read_slot(block_dev_t *d, int slot, slot_meta_t *m, u8 **out)
{
    *out = NULL;
    u8 h[512];
    if (block_read(d, slot_lba(slot), 1, h) < 0) return -1;
    if (memcmp(h, SLOT_MAGIC, 8) || rd32(h + 8) != SLOT_VERSION) return -1;
    if (rd32(h + 28) != PSTORE_SLOT_SECTORS) return -1;
    u32 len = rd32(h + 16);
    if (len > PSTORE_PAYLOAD_MAX || len < 8) return -1;
    if (rd32(h + 24) != crc_buf(h, 24)) return -1;

    u32 sectors = (len + 511u) / 512u;
    u8 *data = (u8 *)kmalloc(sectors * 512u);
    if (!data) return -2;
    for (u32 at = 0; at < sectors; ) {
        u32 n = sectors - at;
        if (n > IO_SECTORS) n = IO_SECTORS;
        if (block_read(d, slot_lba(slot) + 1 + at, n, data + at * 512u) < 0) {
            kfree(data); return -1;
        }
        at += n;
    }
    if (crc_buf(data, len) != rd32(h + 20) || !archive_valid(data, len)) {
        kfree(data); return -1;
    }
    m->generation = rd32(h + 12);
    m->payload_len = len;
    m->payload_crc = rd32(h + 20);
    *out = data;
    return 0;
}

/* Write payload first and its authenticating header last, then read the whole
 * slot back.  No caller is allowed to treat an earlier return path as success. */
static int write_slot(block_dev_t *d, int slot, u32 gen, u8 *data, u32 len)
{
    if (len < 8 || len > PSTORE_PAYLOAD_MAX || !archive_valid(data, len)) return -1;
    u32 sectors = (len + 511u) / 512u;
    for (u32 at = 0; at < sectors; ) {
        u32 n = sectors - at;
        if (n > IO_SECTORS) n = IO_SECTORS;
        if (block_write(d, slot_lba(slot) + 1 + at, n, data + at * 512u) < 0) { serial_write("PSTORE: data write failed\n"); return -1; }
        at += n;
    }
    if (block_sync(d) < 0) { serial_write("PSTORE: data sync failed\n"); return -1; }

    u8 h[512];
    memset(h, 0, sizeof h);
    memcpy(h, SLOT_MAGIC, 8);
    wr32(h + 8, SLOT_VERSION);
    wr32(h + 12, gen);
    wr32(h + 16, len);
    wr32(h + 20, crc_buf(data, len));
    wr32(h + 24, crc_buf(h, 24));
    wr32(h + 28, PSTORE_SLOT_SECTORS);
    if (block_write(d, slot_lba(slot), 1, h) < 0) { serial_write("PSTORE: header write failed\n"); return -1; }
    if (block_sync(d) < 0) { serial_write("PSTORE: header sync failed\n"); return -1; }

    slot_meta_t check;
    u8 *back = NULL;
    if (read_slot(d, slot, &check, &back) < 0) { serial_write("PSTORE: read-back slot failed\n"); return -1; }
    int ok = check.generation == gen && check.payload_len == len &&
             check.payload_crc == crc_buf(data, len) && crc_buf(back, len) == check.payload_crc;
    kfree(back);
    if (!ok) serial_write("PSTORE: read-back checksum mismatch\n");
    return ok ? 0 : -1;
}

static int load_archive(const u8 *p, u32 len)
{
    u32 count = rd32(p + 4), at = 8;
    dstore_pending_reset();
    for (u32 i = 0; i < count; i++) {
        u32 nl = (u32)p[at] | ((u32)p[at + 1] << 8);
        u32 fl = (u32)p[at + 2] | ((u32)p[at + 3] << 8);
        u32 size = rd32(p + at + 4);
        at += 8;
        char name[FS_NAMELEN];
        memcpy(name, p + at, nl); name[nl] = 0;
        at += nl;
        if ((fl & FS_FILE_DISK) && size == 12) {
            /* contents in the big storage area: size, first sector, sectors */
            u32 real = rd32(p + at), lba = rd32(p + at + 4), secs = rd32(p + at + 8);
            at += size;
            if (!dstore_valid(lba, secs) || real / 512u + (real % 512u ? 1u : 0u) > secs) {
                serial_write("PSTORE: big file not found on this stick, skipped\n");
                continue;
            }
            file_t *f = fs_create(name);
            if (!f) return -1;
            if (f->data && f->cap) kfree(f->data);
            f->data = NULL; f->cap = 0; f->size = real;
            f->dlba = lba; f->dsecs = secs;
            f->flags |= FS_FILE_PERSIST | FS_FILE_DISK;
            dstore_pending_add(lba, secs);
            continue;
        }
        if (fs_write(name, (const char *)p + at, size) != (int)size) return -1;
        file_t *f = fs_find(name);
        if (!f) return -1;
        f->flags |= FS_FILE_PERSIST;
        at += size;
    }
    return at == len ? 0 : -1;
}

static int format_at(block_dev_t *d);

static int probe_at(block_dev_t *d, u32 base)
{
    if (!d || d->sector_size != 512 || d->sector_count < base + PSTORE_TOTAL_SECTORS) return -1;
    base_lba = base;
    slot_meta_t meta[PSTORE_SLOT_COUNT];
    u8 *data[PSTORE_SLOT_COUNT];
    int valid[PSTORE_SLOT_COUNT];
    for (int i = 0; i < PSTORE_SLOT_COUNT; i++) {
        data[i] = NULL;
        valid[i] = read_slot(d, i, &meta[i], &data[i]) == 0;
    }
    int best = -1;
    for (int i = 0; i < PSTORE_SLOT_COUNT; i++)
        if (valid[i] && (best < 0 || meta[i].generation > meta[best].generation)) best = i;
    if (best < 0) return -1;
    for (int i = 0; i < PSTORE_SLOT_COUNT; i++) if (i != best) kfree(data[i]);
    active_dev = d;
    active_slot = best;
    generation = meta[best].generation;
    used_bytes = meta[best].payload_len;
    int r = load_archive(data[best], used_bytes);
    kfree(data[best]);
    if (r < 0) { active_dev = NULL; active_slot = -1; return -1; }
    ready = 1;
    dstore_committed();
    return 0;
}

static int probe_device(block_dev_t *d)
{
    u32 base;
    if (!d || !d->online) return -1;
    fat_part_found = 0xFFFFFFFFu;
    if (locate_persist_file(d, &base) == 0) {
        base_is_file = 1;
        /* the big area must be known before the archive names files in it */
        dstore_setup(d, fat_part_found);
        if (probe_at(d, base) == 0) return 0;
        /* PICOOS/PERSIST.BIN is PicoOS's own storage file: preparing it is
         * safe.  Nothing outside that file is ever written. */
        serial_write("PSTORE: preparing PICOOS/PERSIST.BIN\n");
        base_lba = base;
        if (format_at(d) == 0 && probe_at(d, base) == 0) return 0;
        dstore_reset();
    }
    base_is_file = 0;
    dstore_setup(d, 0xFFFFFFFFu);
    if (probe_at(d, PSTORE_LBA) == 0) return 0;
    dstore_reset();
    return -1;
}

void pstore_init(void)
{
    dstore_reset();
    active_dev = NULL;
    active_slot = -1;
    ready = busy = batch_depth = 0;
    generation = used_bytes = 0;
    for (int i = 0; i < block_count(); i++)
        if (probe_device(block_at(i)) == 0) return;
}

int pstore_available(void)
{
    return ready && active_dev && active_dev->online && active_slot >= 0;
}

void pstore_service(void)
{
    static block_dev_t *seen;
    static int seen_count = -1;
    if (pstore_available()) return;
    if (ready) {
        /* The device disappeared. Do not retain a stale success state or
         * reuse an old slot number when another stick is attached. */
        ready = 0;
        batch_depth = 0;
        active_dev = NULL;
        active_slot = -1;
        seen = NULL;
        seen_count = -1;
    }
    int count = block_count();
    block_dev_t *first = count ? block_at(0) : NULL;
    if (first == seen && count == seen_count) return;
    seen = first;
    seen_count = count;
    if (count) pstore_init();
}

u32 pstore_used_bytes(void) { return used_bytes; }
u32 pstore_generation(void) { return generation; }
const char *pstore_device_name(void) { return pstore_available() ? active_dev->name : NULL; }

int pstore_batch_active(void) { return batch_depth > 0; }
int pstore_batch_begin(void)
{
    if (!pstore_available() || batch_depth >= 255) return -1;
    batch_depth++;
    return 0;
}
void pstore_batch_abort(void)
{
    if (batch_depth > 0) batch_depth--;
}
int pstore_batch_commit(void)
{
    if (!batch_depth || !pstore_available()) return -1;
    if (batch_depth > 1) { batch_depth--; return 0; }
    batch_depth = 0;                 /* pstore_commit itself is not deferred */
    int r = pstore_commit();
    if (r < 0) batch_depth = 1;     /* owner can still roll back RAM safely */
    return r;
}

int pstore_commit(void)
{
    if (!pstore_available() || batch_depth) return -1;
    while (busy) task_yield();
    busy = 1;
    int tries = 0;
again:
    dstore_pending_reset();

    u32 count = 0, len = 8;
    for (int i = 0;; i++) {
        file_t *f = fs_at(i);
        if (!f) break;
        if (!(f->flags & FS_FILE_PERSIST)) continue;
        u32 nl = (u32)strlen(f->name);
        u32 sz = (f->flags & FS_FILE_DISK) ? 12u : f->size;
        if (sz > PSTORE_PAYLOAD_MAX || len > PSTORE_PAYLOAD_MAX - (8 + nl) ||
            sz > PSTORE_PAYLOAD_MAX - (len + 8 + nl)) { busy = 0; return -2; }
        len += 8 + nl + sz;
        count++;
    }
    u32 sectors = (len + 511u) / 512u;
    u8 *data = (u8 *)kmalloc(sectors * 512u);
    if (!data) { busy = 0; return -2; }
    memset(data, 0, sectors * 512u);
    memcpy(data, ARCH_MAGIC, 4);
    wr32(data + 4, count);
    u32 at = 8, count2 = 0;
    for (int i = 0;; i++) {
        file_t *f = fs_at(i);
        if (!f) break;
        if (!(f->flags & FS_FILE_PERSIST)) continue;
        u32 nl = (u32)strlen(f->name);
        u32 need = 8 + nl + ((f->flags & FS_FILE_DISK) ? 12u : f->size);
        if (++count2 > count || need > len - at || ((f->flags & FS_FILE_DISK) == 0 && f->size && !f->data)) {
            /* another task changed the files while this one was copying */
            kfree(data);
            if (++tries > 8) { busy = 0; return -1; }
            task_yield();
            goto again;
        }
        wr16(data + at, nl);
        wr16(data + at + 2, (u32)f->flags & 0xFFFFu);
        if (f->flags & FS_FILE_DISK) {
            wr32(data + at + 4, 12);
            at += 8;
            memcpy(data + at, f->name, nl); at += nl;
            wr32(data + at, f->size); wr32(data + at + 4, f->dlba); wr32(data + at + 8, f->dsecs);
            dstore_pending_add(f->dlba, f->dsecs);
            at += 12;
            continue;
        }
        wr32(data + at + 4, f->size);
        at += 8;
        memcpy(data + at, f->name, nl); at += nl;
        if (f->size) memcpy(data + at, f->data, f->size);
        at += f->size;
    }

    if (count2 != count || at != len) {
        kfree(data);
        if (++tries > 8) { busy = 0; return -1; }
        task_yield();
        goto again;
    }
    int next = 1 - active_slot;
    int r = write_slot(active_dev, next, generation + 1, data, len);
    if (r == 0) {
        active_slot = next;
        generation++;
        used_bytes = len;
        dstore_committed();
    }
    kfree(data);
    busy = 0;
    return r;
}

/* Explicit formatting is used by tests and image/recovery tooling only.
 * Normal boot never formats an unrecognised disk. */
int pstore_format(block_dev_t *d)
{
    base_lba = PSTORE_LBA;
    base_is_file = 0;
    return format_at(d);
}

static int format_at(block_dev_t *d)
{
    batch_depth = 0;
    if (!d || d->sector_size != 512 || d->sector_count < base_lba + PSTORE_TOTAL_SECTORS) return -1;
    u8 empty[512];
    memset(empty, 0, sizeof empty);
    if (block_write(d, slot_lba(1), 1, empty) < 0) return -1;
    memcpy(empty, ARCH_MAGIC, 4);
    wr32(empty + 4, 0);
    if (write_slot(d, 0, 1, empty, 8) < 0 || block_sync(d) < 0) return -1;
    return 0;
}

void pstore_status(char *out, int max)
{
    if (!out || max <= 0) return;
    out[0] = 0;
    if (!pstore_available()) {
        strncpy(out, "Persistent USB storage unavailable", (u32)max - 1);
        out[max - 1] = 0;
        return;
    }
    strncpy(out, "Verified USB saves: ", (u32)max - 1);
    out[max - 1] = 0;
    strncat(out, active_dev->name, (u32)max);
    if (base_is_file) strncat(out, " (PICOOS/PERSIST.BIN)", (u32)max);
    char n[24];
    utoa(used_bytes, n, 10);
    strncat(out, ", ", (u32)max); strncat(out, n, (u32)max);
    strncat(out, " bytes, generation ", (u32)max);
    utoa(generation, n, 10); strncat(out, n, (u32)max);
    char big[96];
    dstore_status(big, sizeof big);
    if (big[0]) { strncat(out, ", ", (u32)max); strncat(out, big, (u32)max); }
}
