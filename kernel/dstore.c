/* dstore.c -- the big storage area: the rest of the USB stick.
 *
 * The verified pstore archive (two 32 MB slots) is the list of files.  Small
 * files keep their bytes inside it; the contents of larger files are stored
 * here, in one contiguous run of sectors each, and the archive only records
 * where.  Writing is copy-on-write: new contents always go to a free run and
 * the archive commit is what makes them visible.  A run that the last
 * committed archive still names is never handed out again, so a power cut at
 * any moment leaves the previous state intact.
 *
 * The area itself is found again at every boot from the stick's layout:
 *   - an .iso or .img written raw to a bigger stick: everything behind the
 *     last structure of the image (partitions, GPT, ISO volume) except the
 *     final MiB;
 *   - a FAT stick: PICOOS/DATA.BIN, DATA2.BIN, ...  When none exist they are
 *     made once from the free clusters (contiguous, at most 4 GB each), so
 *     the files also show up - with their size - on other computers.
 * Nothing outside these places is ever written.
 */
#include "pico.h"
#include "pstore.h"
#include "dstore.h"

#define MIN_EXT   32768u          /* 16 MiB: smaller leftovers are ignored */
#define ALIGN     2048u           /* 1 MiB */
#define IO_SECS   128u            /* the block drivers' largest transfer   */
#define NWRITERS  8
#define NO_PART   0xFFFFFFFFu

typedef struct { u32 lba, n; } run_t;

static block_dev_t *dev;
static run_t ext[DSTORE_MAX_EXT];
static int next;
static int fat_files, fat_created;
static kmutex_t lock;             /* sec, big and the FAT cache */
static u8 sec[512];
static u8 *big;                   /* IO_SECS sectors */

static run_t com[FS_MAXFILES];    /* runs named by the last commit */
static int ncom;
static run_t pend[FS_MAXFILES];   /* runs named by the commit in flight */
static int npend;
static run_t tmp[FS_MAXFILES * 3 + NWRITERS + 4];

typedef struct {
    int used, owner, handle, refs, dead;
    char name[FS_NAMELEN];
    u32 lba, secs;                /* reserved run (big area)            */
    u8 *ram; u32 ramcap;          /* no big area: buffered for archive  */
    u32 hi;                       /* end of the highest byte written    */
    int open_size;                /* size unknown: run trimmed at finish */
} writer_t;
static writer_t wr[NWRITERS];
static int next_handle = 1;

static u32 rd16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }
static u32 rd32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static void wr16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void wr32(u8 *p, u32 v) { wr16(p, v); wr16(p + 2, v >> 16); }
static u32 secs_for(u32 bytes) { return bytes / 512u + (bytes % 512u ? 1u : 0u); }

static void add_ext(u32 lba, u32 n)
{
    if (next >= DSTORE_MAX_EXT || n < MIN_EXT) return;
    ext[next].lba = lba;
    ext[next].n = n;
    next++;
}

/* ------------------------------------------------ raw rest of the stick --
 * The first sector behind everything the stick's own structures describe.
 * Every source only ever raises the answer, so a garbage value can make
 * the area smaller or empty but never let it overlap real data. */
static u32 used_end(block_dev_t *d)
{
    u32 total = d->sector_count, end = 0;
    if (block_read(d, 0, 1, sec) < 0) return total;
    if (!memcmp(sec + 3, "NTFS    ", 8) || !memcmp(sec + 3, "EXFAT   ", 8)) return total;
    if ((sec[0] == 0xEB || sec[0] == 0xE9) && rd16(sec + 11) == 512 && sec[13] &&
        !(sec[13] & (sec[13] - 1)) && rd16(sec + 14) && (sec[16] == 1 || sec[16] == 2)) {
        u32 tot = rd16(sec + 19) ? rd16(sec + 19) : rd32(sec + 32);   /* FAT, no MBR */
        if (tot > end) end = tot;
    }
    if (sec[510] == 0x55 && sec[511] == 0xAA) {
        for (int i = 0; i < 4; i++) {
            const u8 *pe = sec + 446 + i * 16;
            u32 s = rd32(pe + 8), n = rd32(pe + 12);
            if (!n) continue;
            if (s >= total || n > total - s) return total;
            if (s + n > end) end = s + n;
        }
    }
    if (block_read(d, 1, 1, sec) < 0) return total;
    if (!memcmp(sec, "EFI PART", 8)) {
        u32 alt = rd32(sec + 32), last = rd32(sec + 48);
        if (rd32(sec + 36) || rd32(sec + 52) || alt >= total - 1 || last >= total) return total;
        if (alt + 1 > end) end = alt + 1;
        if (last + 1 > end) end = last + 1;
        u32 elba = rd32(sec + 72), cnt = rd32(sec + 80), esz = rd32(sec + 84);
        if (esz >= 128 && esz <= 512 && !(512 % esz) && elba < total) {
            if (cnt > 128) cnt = 128;
            u32 per = 512 / esz;
            for (u32 i = 0; i < cnt; i++) {
                if (i % per == 0 && block_read(d, elba + i / per, 1, sec) < 0) return total;
                const u8 *pe = sec + (i % per) * esz;
                int used = 0;
                for (int k = 0; k < 16; k++) if (pe[k]) used = 1;
                if (!used) continue;
                u32 l = rd32(pe + 40);
                if (rd32(pe + 44) || l >= total) return total;
                if (l + 1 > end) end = l + 1;
            }
        }
    }
    if (block_read(d, 64, 1, sec) == 0 && sec[0] == 1 && !memcmp(sec + 1, "CD001", 5)) {
        u32 vol = rd32(sec + 80);                      /* 2048-byte blocks */
        if (vol >= total / 4) return total;
        if (vol * 4 > end) end = vol * 4;
    }
    return end ? end : total;            /* nothing recognisable: touch nothing */
}

static void raw_tail(block_dev_t *d)
{
    u32 total = d->sector_count, end = used_end(d);
    if (end >= total || total < 4 * ALIGN || end > total - 4 * ALIGN) return;
    u32 start = (end + ALIGN - 1) / ALIGN * ALIGN + ALIGN;
    u32 stop = total - ALIGN;
    if (stop > start) add_ext(start, stop - start);
}

/* ------------------------------------------------- FAT: DATA*.BIN files -- */
typedef struct {
    u32 part, spc, fat_lba, fsz, nf, data_lba, nclus, root_lba, root_secs, root_clus, fsinfo;
    int fat32;
} fv_t;

static u32 fcache = 0xFFFFFFFFu;  /* FAT window (IO_SECS sectors) in big */

static int fv_mount(block_dev_t *d, u32 part, fv_t *f)
{
    if (part >= d->sector_count || block_read(d, part, 1, sec) < 0) return -1;
    if (sec[510] != 0x55 || sec[511] != 0xAA || rd16(sec + 11) != 512) return -1;
    u32 spc = sec[13], res = rd16(sec + 14), nf = sec[16], rootent = rd16(sec + 17);
    u32 tot = rd16(sec + 19) ? rd16(sec + 19) : rd32(sec + 32);
    u32 fsz = rd16(sec + 22) ? rd16(sec + 22) : rd32(sec + 36);
    if (!spc || (spc & (spc - 1)) || !res || nf < 1 || nf > 2 || !fsz || !tot) return -1;
    u32 rs = (rootent * 32u + 511u) / 512u, meta = res + nf * fsz + rs;
    if (meta >= tot || part + tot > d->sector_count) return -1;
    f->part = part; f->spc = spc; f->fat_lba = part + res; f->fsz = fsz; f->nf = nf;
    f->root_lba = part + res + nf * fsz; f->root_secs = rs; f->data_lba = part + meta;
    f->nclus = (tot - meta) / spc;
    if (f->nclus < 4085) return -1;
    f->fat32 = f->nclus >= 65525;
    f->root_clus = f->fat32 ? rd32(sec + 44) : 0;
    f->fsinfo = f->fat32 && rd16(sec + 48) && rd16(sec + 48) < res ? part + rd16(sec + 48) : 0;
    /* the FAT must have an entry for every cluster */
    if ((f->nclus + 2) * (f->fat32 ? 4u : 2u) > fsz * 512u) return -1;
    fcache = 0xFFFFFFFFu;
    return 0;
}

static u32 fv_get(fv_t *f, u32 c)
{
    u32 off = c * (f->fat32 ? 4u : 2u), win = off / (IO_SECS * 512u);
    if (win != fcache) {
        u32 first = win * IO_SECS, n = f->fsz - first;
        if (n > IO_SECS) n = IO_SECS;
        if (block_read(dev, f->fat_lba + first, n, big) < 0) { fcache = 0xFFFFFFFFu; return 0x0FFFFFFFu; }
        fcache = win;
    }
    off %= IO_SECS * 512u;
    if (f->fat32) return rd32(big + off) & 0x0FFFFFFFu;
    u32 v = rd16(big + off);
    return v >= 0xFFF8u ? 0x0FFFFFFFu : v;
}

/* the directory entry named n11 in directory cluster dir (0 = FAT16 root) */
static int fv_find(fv_t *f, u32 dir, const char *n11, u32 *clus, u32 *size, u8 *attr)
{
    for (u32 guard = 0; guard < 65536u; guard++) {
        u32 lba, n;
        if (!dir) { lba = f->root_lba; n = f->root_secs; }
        else if (dir >= 2 && dir < f->nclus + 2) { lba = f->data_lba + (dir - 2) * f->spc; n = f->spc; }
        else return -1;
        for (u32 s = 0; s < n; s++) {
            if (block_read(dev, lba + s, 1, sec) < 0) return -1;
            for (int o = 0; o < 512; o += 32) {
                u8 *e = sec + o;
                if (!e[0]) return -1;
                if (e[0] == 0xE5 || (e[11] & 0x0F) == 0x0F || (e[11] & 0x08)) continue;
                int eq = 1;
                for (int i = 0; i < 11 && eq; i++) {
                    int c = e[i];
                    if (c >= 'a' && c <= 'z') c -= 32;
                    if (c != n11[i]) eq = 0;
                }
                if (!eq) continue;
                *clus = (f->fat32 ? (rd16(e + 20) << 16) : 0) | rd16(e + 26);
                *size = rd32(e + 28);
                *attr = e[11];
                return 0;
            }
        }
        if (!dir) return -1;
        dir = fv_get(f, dir);
    }
    return -1;
}

static int fv_contig(fv_t *f, u32 c, u32 n)
{
    for (u32 i = 0; i + 1 < n; i++) if (fv_get(f, c + i) != c + i + 1) return 0;
    return 1;
}

static void fv_largest_free(fv_t *f, u32 *start, u32 *len)
{
    u32 best = 0, bs = 0, cur = 0, cs = 0;
    for (u32 c = 2; c < f->nclus + 2; c++) {
        if (fv_get(f, c) == 0) {
            if (!cur) cs = c;
            if (++cur > best) { best = cur; bs = cs; }
        } else cur = 0;
    }
    *start = bs; *len = best;
}

/* chain c0 .. c0+n-1 in every copy of the FAT */
static int fv_chain(fv_t *f, u32 c0, u32 n)
{
    u32 es = f->fat32 ? 4u : 2u, wb = IO_SECS * 512u;
    u32 w0 = c0 * es / wb, w1 = ((c0 + n) * es - 1) / wb;
    fcache = 0xFFFFFFFFu;
    for (u32 w = w0; w <= w1; w++) {
        u32 first = w * IO_SECS, cnt = f->fsz - first;
        if (cnt > IO_SECS) cnt = IO_SECS;
        if (block_read(dev, f->fat_lba + first, cnt, big) < 0) return -1;
        u32 a = w * wb / es, b = (w + 1) * wb / es;
        if (a < c0) a = c0;
        if (b > c0 + n) b = c0 + n;
        for (u32 c = a; c < b; c++) {
            u8 *p = big + (c * es - w * wb);
            int last = c == c0 + n - 1;
            if (f->fat32) wr32(p, (rd32(p) & 0xF0000000u) | (last ? 0x0FFFFFFFu : c + 1));
            else wr16(p, last ? 0xFFFFu : c + 1);
        }
        for (u32 k = 0; k < f->nf; k++)
            if (block_write(dev, f->fat_lba + k * f->fsz + first, cnt, big) < 0) return -1;
    }
    fcache = 0xFFFFFFFFu;
    return 0;
}

static int fv_add_entry(fv_t *f, u32 dir, const char *n11, u32 clus, u32 size)
{
    for (u32 guard = 0; guard < 65536u && dir >= 2 && dir < f->nclus + 2; guard++) {
        u32 lba = f->data_lba + (dir - 2) * f->spc;
        for (u32 s = 0; s < f->spc; s++) {
            if (block_read(dev, lba + s, 1, sec) < 0) return -1;
            for (int o = 0; o < 512; o += 32) {
                u8 *e = sec + o;
                if (e[0] && e[0] != 0xE5) continue;
                memset(e, 0, 32);
                memcpy(e, n11, 11);
                e[11] = 0x21;                       /* read-only + archive */
                u32 t = 12u << 11, dt = ((2026u - 1980u) << 9) | (1u << 5) | 1u;
                wr16(e + 14, t); wr16(e + 16, dt); wr16(e + 18, dt);
                wr16(e + 22, t); wr16(e + 24, dt);
                wr16(e + 20, f->fat32 ? clus >> 16 : 0);
                wr16(e + 26, clus);
                wr32(e + 28, size);
                return block_write(dev, lba + s, 1, sec);
            }
        }
        dir = fv_get(f, dir);
    }
    return -1;
}

static void fat_area(block_dev_t *d, u32 part)
{
    static const char *names[8] = {
        "DATA    BIN", "DATA2   BIN", "DATA3   BIN", "DATA4   BIN",
        "DATA5   BIN", "DATA6   BIN", "DATA7   BIN", "DATA8   BIN"
    };
    fv_t f;
    u32 pc, c, sz; u8 at;
    if (fv_mount(d, part, &f) < 0) return;
    if (fv_find(&f, f.root_clus, "PICOOS     ", &pc, &sz, &at) < 0 || !(at & 0x10)) return;
    u32 cb = f.spc * 512u;
    for (int i = 0; i < 8; i++) {
        if (fv_find(&f, pc, names[i], &c, &sz, &at) < 0) continue;
        fat_files++;
        u32 ncl = sz / cb;
        if ((at & 0x18) || c < 2 || !ncl || c + ncl > f.nclus + 2 || !fv_contig(&f, c, ncl)) {
            serial_write("DSTORE: a DATA file is fragmented or damaged - skipped\n");
            continue;
        }
        add_ext(f.data_lba + (c - 2) * f.spc, ncl * f.spc);
    }
    if (fat_files) return;

    /* first boot on this stick: turn the free space into DATA files */
    u32 maxcl = 0xFFFFFFFFu / cb;
    u32 keep = (1024u * 1024u + cb - 1u) / cb;   /* 1 MiB stays free for the FAT side */
    u32 mincl = MIN_EXT / f.spc;
    int k = 0;
    for (int pass = 0; pass < 4 && k < 8 && next < DSTORE_MAX_EXT; pass++) {
        u32 s, n;
        fv_largest_free(&f, &s, &n);
        if (pass == 0) { if (n <= keep) break; n -= keep; }
        if (n < mincl) break;
        while (n >= mincl && k < 8 && next < DSTORE_MAX_EXT) {
            u32 take = n > maxcl ? maxcl : n;
            if (fv_chain(&f, s, take) < 0 || fv_add_entry(&f, pc, names[k], s, take * cb) < 0) {
                serial_write("DSTORE: could not create a DATA file\n");
                pass = 99;
                break;
            }
            add_ext(f.data_lba + (s - 2) * f.spc, take * f.spc);
            k++; s += take; n -= take;
        }
    }
    if (!k) return;
    fat_created = k;
    if (f.fsinfo && block_read(d, f.fsinfo, 1, sec) == 0 &&
        rd32(sec) == 0x41615252u && rd32(sec + 484) == 0x61417272u) {
        wr32(sec + 488, 0xFFFFFFFFu);            /* free count: unknown */
        wr32(sec + 492, 0xFFFFFFFFu);
        block_write(d, f.fsinfo, 1, sec);
    }
    block_sync(d);
    serial_write("DSTORE: created DATA files from the free space\n");
}

/* ------------------------------------------------------------- setup -- */
static void writers_drop_all(void)
{
    for (int i = 0; i < NWRITERS; i++) {
        writer_t *w = &wr[i];
        if (!w->used) continue;
        w->dead = 1;
        if (!w->refs) {
            if (w->ram) kfree(w->ram);
            memset(w, 0, sizeof *w);
        }
    }
}

void dstore_reset(void)
{
    u32 f = irq_save();
    dev = NULL;
    next = 0;
    ncom = 0;
    fat_files = fat_created = 0;
    irq_restore(f);
    writers_drop_all();
}

void dstore_setup(block_dev_t *d, u32 fat_part)
{
    dstore_reset();
    if (!d || !d->online || d->sector_size != 512 || !d->write) return;
    if (!big) {
        big = (u8 *)kmalloc(IO_SECS * 512u);
        if (!big) return;
        mem_disown(big);
    }
    kmutex_lock(&lock);
    dev = d;
    raw_tail(d);
    if (fat_part != NO_PART) fat_area(d, fat_part);
    kmutex_unlock(&lock);
    if (!next) dev = NULL;
    else {
        char n[16];
        u32 tot = 0;
        for (int i = 0; i < next; i++) tot += ext[i].n / 2048u;
        utoa(tot, n, 10);
        serial_write("DSTORE: big storage MiB="); serial_write(n); serial_write("\n");
    }
}

int dstore_ready(void) { return dev && dev->online && next > 0; }

int dstore_valid(u32 lba, u32 n)
{
    if (!dstore_ready() || !n) return 0;
    for (int i = 0; i < next; i++)
        if (lba >= ext[i].lba && n <= ext[i].n && lba - ext[i].lba <= ext[i].n - n) return 1;
    return 0;
}

/* --------------------------------------------------------- allocation -- */
static void cleanup(void)
{
    for (int i = 0; i < NWRITERS; i++) {
        writer_t *w = &wr[i];
        if (!w->used) continue;
        if (w->owner > 0 && task_done(w->owner)) w->dead = 1;
        if (w->dead && !w->refs) {
            u8 *r = w->ram;
            memset(w, 0, sizeof *w);
            if (r) kfree(r);
        }
    }
}

/* every run that is in use, sorted; call with interrupts off */
static int gather_ex(int report)
{
    int n = 0, max = (int)(sizeof tmp / sizeof tmp[0]);
    for (int i = 0; n < max; i++) {
        file_t *f = fs_at(i);
        if (!f) break;
        if ((f->flags & FS_FILE_DISK) && f->dsecs) { tmp[n].lba = f->dlba; tmp[n].n = f->dsecs; n++; }
    }
    for (int i = 0; i < ncom && n < max; i++) tmp[n++] = com[i];
    for (int i = 0; i < npend && n < max; i++) tmp[n++] = pend[i];
    for (int i = 0; i < NWRITERS && n < max; i++)
        if (wr[i].used && wr[i].secs) {
            u32 k = wr[i].secs;
            /* for the free-space report a stream of unknown size only
             * counts what it has written so far */
            if (report && wr[i].open_size) { k = secs_for(wr[i].hi); if (!k) continue; }
            tmp[n].lba = wr[i].lba; tmp[n].n = k; n++;
        }
    for (int i = 1; i < n; i++) {
        run_t v = tmp[i]; int j = i - 1;
        while (j >= 0 && tmp[j].lba > v.lba) { tmp[j + 1] = tmp[j]; j--; }
        tmp[j + 1] = v;
    }
    return n;
}

static int gather(void) { return gather_ex(0); }

/* walk the gaps: want > 0 = best fit for want sectors, want 0 = largest */
static int gaps(int n, u32 want, u32 *best_lba, u32 *best_n, u32 *sum, u32 *largest)
{
    int found = 0;
    u32 s = 0, lg = 0, bl = 0, bn = 0;
    for (int e = 0; e < next; e++) {
        u32 cur = ext[e].lba, end = ext[e].lba + ext[e].n;
        for (int j = 0; j <= n; j++) {
            u32 a, b;
            if (j < n) {
                if (tmp[j].lba + tmp[j].n <= cur) continue;
                a = tmp[j].lba < end ? tmp[j].lba : end;
                b = tmp[j].lba + tmp[j].n;
            } else { a = end; b = end; }
            if (a > cur) {
                u32 g = a - cur;
                s += g;
                if (g > lg) lg = g;
                if (want ? (g >= want && (!found || g < bn)) : (!found || g > bn)) {
                    found = 1; bl = cur; bn = g;
                }
            }
            if (b > cur) cur = b;
            if (cur >= end) break;
        }
    }
    if (best_lba) *best_lba = bl;
    if (best_n) *best_n = bn;
    if (sum) *sum = s;
    if (largest) *largest = lg;
    return found;
}

u32 dstore_free(u32 *largest, u32 *total)
{
    u32 s = 0, lg = 0, t = 0;
    if (dstore_ready()) {
        cleanup();
        u32 f = irq_save();
        int n = gather_ex(1);
        gaps(n, 0, NULL, NULL, &s, &lg);
        irq_restore(f);
        for (int i = 0; i < next; i++) t += ext[i].n;
    }
    if (largest) *largest = lg;
    if (total) *total = t;
    return s;
}

/* The archive being written (or loaded) names exactly these runs: they are
 * protected from the moment they are serialised, and become the durable
 * set when the commit succeeds. */
void dstore_pending_reset(void)
{
    u32 f = irq_save();
    npend = 0;
    irq_restore(f);
}

void dstore_pending_add(u32 lba, u32 sectors)
{
    u32 f = irq_save();
    if (npend < FS_MAXFILES && sectors) { pend[npend].lba = lba; pend[npend].n = sectors; npend++; }
    irq_restore(f);
}

void dstore_committed(void)
{
    u32 f = irq_save();
    for (int i = 0; i < npend; i++) com[i] = pend[i];
    ncom = npend;
    irq_restore(f);
}

/* ------------------------------------------------------------- I/O -- */
static int disk_io(u32 lba, u32 off, u8 *p, u32 len, int write)
{
    u32 s = lba + off / 512u, o = off % 512u;
    if (o) {
        if (block_read(dev, s, 1, sec) < 0) return -1;
        u32 n = 512u - o; if (n > len) n = len;
        if (write) { memcpy(sec + o, p, n); if (block_write(dev, s, 1, sec) < 0) return -1; }
        else memcpy(p, sec + o, n);
        p += n; len -= n; s++;
    }
    while (len >= 512u) {
        u32 k = len / 512u; if (k > IO_SECS) k = IO_SECS;
        if (write) { memcpy(big, p, k * 512u); if (block_write(dev, s, k, big) < 0) return -1; }
        else { if (block_read(dev, s, k, big) < 0) return -1; memcpy(p, big, k * 512u); }
        s += k; p += k * 512u; len -= k * 512u;
    }
    if (len) {
        if (block_read(dev, s, 1, sec) < 0) return -1;
        if (write) { memcpy(sec, p, len); if (block_write(dev, s, 1, sec) < 0) return -1; }
        else memcpy(p, sec, len);
    }
    return 0;
}

int dstore_read(u32 lba, u32 off, void *buf, u32 len)
{
    if (!len) return 0;
    if (!dstore_ready() || !buf) return -1;
    kmutex_lock(&lock);
    int r = disk_io(lba, off, (u8 *)buf, len, 0);
    kmutex_unlock(&lock);
    return r;
}

/* ----------------------------------------------------------- writers -- */
static writer_t *find_w(int h)
{
    if (h <= 0) return NULL;
    for (int i = 0; i < NWRITERS; i++) if (wr[i].used && wr[i].handle == h) return &wr[i];
    return NULL;
}

static u32 archive_room(void)
{
    u32 used = pstore_used_bytes() + 64u * 1024u;     /* list growth margin */
    return used < PSTORE_PAYLOAD_MAX ? PSTORE_PAYLOAD_MAX - used : 0;
}

int dw_create(const char *name, u32 size, int owner)
{
    if (!name || !name[0] || strlen(name) >= FS_NAMELEN) return -1;
    if (!pstore_available()) return -4;
    cleanup();
    int big_area = dstore_ready();
    if (!big_area && size > archive_room()) return -2;
    u32 f = irq_save();
    writer_t *w = NULL;
    for (int i = 0; i < NWRITERS; i++) if (!wr[i].used) { w = &wr[i]; break; }
    if (!w) { irq_restore(f); return -12; }
    u32 lba = 0, n = 0;
    if (big_area) {
        u32 want = secs_for(size);
        int cnt = gather();
        if (!gaps(cnt, want, &lba, &n, NULL, NULL) || !n) { irq_restore(f); return -2; }
        if (want) n = want;
    }
    memset(w, 0, sizeof *w);
    w->used = 1; w->owner = owner; w->lba = lba; w->secs = n;
    w->open_size = size == 0;
    w->handle = next_handle++;
    if (next_handle <= 0) next_handle = 1;
    strcpy(w->name, name);
    int h = w->handle;
    irq_restore(f);
    if (!big_area && size) {
        u8 *b = (u8 *)kmalloc(size);
        if (!b) { dw_abort(h, owner); return -5; }
        mem_disown(b);
        w->ram = b; w->ramcap = size;
    }
    return h;
}

u32 dw_capacity(int h)
{
    writer_t *w = find_w(h);
    if (!w) return 0;
    if (w->secs) return w->secs >= 0x800000u ? 0xFFFFFFFFu : w->secs * 512u;
    return archive_room();
}

int dw_resize(int h, int owner, u32 size)
{
    writer_t *w = find_w(h);
    if (!w || w->dead || w->owner != owner) return -1;
    if (!w->secs) return size <= archive_room() ? 0 : -2;
    u32 want = secs_for(size);
    if (!want) want = 1;
    if (want <= w->secs) { w->secs = want; return 0; }
    /* growing: only if the sectors right behind the run are free */
    u32 f = irq_save();
    int ok = 0;
    u32 add = want - w->secs, from = w->lba + w->secs;
    for (int e = 0; e < next; e++) {
        if (w->lba < ext[e].lba || w->lba >= ext[e].lba + ext[e].n) continue;
        if (want > ext[e].lba + ext[e].n - w->lba) break;
        ok = 1;
        int cnt = gather();
        for (int j = 0; j < cnt && ok; j++)
            if (tmp[j].lba < from + add && tmp[j].lba + tmp[j].n > from) ok = 0;
    }
    if (ok) w->secs = want;
    irq_restore(f);
    return ok ? 0 : -2;
}

static int do_write(writer_t *w, u32 off, const void *buf, u32 len)
{
    if (!len) return 0;
    if (!buf || off + len < off) return -1;
    u32 end = off + len;
    if (w->secs) {
        if (secs_for(end) > w->secs) return -2;
        if (!dstore_ready()) return -1;
        kmutex_lock(&lock);
        int r = disk_io(w->lba, off, (u8 *)buf, len, 1);
        kmutex_unlock(&lock);
        if (r < 0) return -1;
    } else {
        if (end > w->ramcap) {
            if (end > archive_room()) return -2;
            u32 nc = w->ramcap ? w->ramcap : 65536u;
            while (nc < end) nc = nc > 0x7FFFFFFFu ? end : nc * 2u;
            u8 *nb = (u8 *)kmalloc(nc);
            if (!nb) return -5;
            mem_disown(nb);
            if (w->ram) { memcpy(nb, w->ram, w->hi); kfree(w->ram); }
            w->ram = nb; w->ramcap = nc;
        }
        memcpy(w->ram + off, buf, len);
    }
    if (end > w->hi) w->hi = end;
    return 0;
}

int dw_write(int h, int owner, u32 off, const void *buf, u32 len)
{
    writer_t *w = find_w(h);
    if (!w || w->dead || w->owner != owner) return -1;
    return do_write(w, off, buf, len);
}

int dw_write_ref(int h, u32 off, const void *buf, u32 len)
{
    writer_t *w = find_w(h);
    if (!w || w->dead) return -45;
    return do_write(w, off, buf, len);
}

int dw_ref(int h, int delta)
{
    u32 f = irq_save();
    writer_t *w = find_w(h);
    if (!w || (delta > 0 && w->dead)) { irq_restore(f); return -1; }
    w->refs += delta;
    if (w->refs < 0) w->refs = 0;
    u8 *r = NULL;
    if (!w->refs && w->dead) { r = w->ram; memset(w, 0, sizeof *w); }
    irq_restore(f);
    if (r) kfree(r);
    return 0;
}

int dw_info(int h, u32 *lba, u32 *sectors)
{
    writer_t *w = find_w(h);
    if (!w || !w->secs) return -1;
    *lba = w->lba; *sectors = w->secs;
    return 0;
}

void dw_release(int h)
{
    u32 f = irq_save();
    writer_t *w = find_w(h);
    u8 *r = NULL;
    if (w) { r = w->ram; memset(w, 0, sizeof *w); }
    irq_restore(f);
    if (r) kfree(r);
}

void dw_abort(int h, int owner)
{
    u32 f = irq_save();
    writer_t *w = find_w(h);
    if (!w || w->owner != owner) { irq_restore(f); return; }
    u8 *r = NULL;
    if (w->refs) w->dead = 1;
    else { r = w->ram; memset(w, 0, sizeof *w); }
    irq_restore(f);
    if (r) kfree(r);
}

int dw_finish(int h, int owner, u32 size)
{
    writer_t *w = find_w(h);
    if (!w || w->dead || w->owner != owner) return -1;
    if (w->refs) return -11;
    if (size > w->hi) { dw_abort(h, owner); return -1; }
    if (!w->secs) {
        char name[FS_NAMELEN];
        strcpy(name, w->name);
        int r = fs_write(name, w->ram ? (const char *)w->ram : "", size);
        dw_release(h);
        if (r < 0 || (u32)r != size) { if (r == -3) fs_delete(name); return r < 0 ? r : -1; }
        return 0;
    }
    if (size < DSTORE_MIN_FILE) {
        /* small after all: keep it in the archive like any other file */
        char name[FS_NAMELEN];
        strcpy(name, w->name);
        char *b = (char *)kmalloc(size + 1);
        if (!b) { dw_release(h); return -5; }
        int r = size ? dstore_read(w->lba, 0, b, size) : 0;
        dw_release(h);
        if (r == 0) r = fs_write(name, b, size);
        kfree(b);
        if (r < 0 || (u32)r != size) { if (r == -3) fs_delete(name); return r < 0 ? r : -1; }
        return 0;
    }
    u32 n = secs_for(size);
    if (n < w->secs) w->secs = n;
    if (block_sync(dev) < 0) { dw_release(h); return -1; }
    char name[FS_NAMELEN];
    strcpy(name, w->name);
    return fs_attach_disk(name, h, size);
}

void dstore_status(char *out, int max)
{
    if (!out || max <= 0) return;
    out[0] = 0;
    if (!dstore_ready()) return;
    u32 lg = 0, tot = 0, fr = dstore_free(&lg, &tot);
    char n[16];
    strncpy(out, "big storage ", (u32)max - 1);
    out[max - 1] = 0;
    utoa(fr / 2048u, n, 10); strncat(out, n, (u32)max);
    strncat(out, " MB free of ", (u32)max);
    utoa(tot / 2048u, n, 10); strncat(out, n, (u32)max);
    strncat(out, " MB", (u32)max);
    if (fat_files || fat_created) strncat(out, " (PICOOS/DATA*.BIN)", (u32)max);
}
