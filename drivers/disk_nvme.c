/* disk_nvme.c -- NVMe SSDs, written for PicoOS from the NVM Express 1.4
 * base specification.  One admin queue pair, one I/O queue pair, polled.
 *
 * READ-ONLY on purpose, like the SATA driver: the SSD in a laptop is where
 * Windows and your files live.  Namespace 1 becomes block device "nvme0".
 */
#include "drv.h"

#define CAP   0x00
#define CC    0x14
#define CSTS  0x1C
#define AQA   0x24
#define ASQ   0x28
#define ACQ   0x30
#define QN    32                     /* entries per queue */

typedef struct {
    u32 *sq; u32 *cq;
    u16 tail, head, phase, qid;
} nq_t;

static struct {
    volatile u8 *r;
    u32 dstrd;
    nq_t aq, io;
    u8 *buf;                         /* 4 KB scratch, page aligned */
    u8 *bounce;                      /* 32 KB, page aligned */
    u32 *prpl;                       /* PRP list page */
    u32 lbas, lsz, nsid;
    char model[41];
    u16 cid;
} N;

static void db(int idx, u32 v) { wr32(N.r, 0x1000 + idx * (4u << N.dstrd), v); }

static int cmd(nq_t *q, const u32 c[16])
{
    u32 *e = q->sq + q->tail * 16;
    for (int i = 0; i < 16; i++) e[i] = c[i];
    e[0] = (e[0] & 0xFFFF) | ((u32)++N.cid << 16);
    q->tail = (u16)((q->tail + 1) % QN);
    barrier();
    db(q->qid * 2, q->tail);
    u32 t0 = K->ms();
    for (;;) {
        volatile u32 *ce = q->cq + q->head * 4;
        if (((ce[3] >> 16) & 1) == q->phase) {
            u32 status = (ce[3] >> 17) & 0x7FFF;
            q->head = (u16)((q->head + 1) % QN);
            if (!q->head) q->phase ^= 1;
            db(q->qid * 2 + 1, q->head);
            return status ? -(int)status : 0;
        }
        if (K->ms() - t0 > 5000) return -0x10000;
    }
}

static int n_read(struct block_dev *bd, unsigned lba, unsigned count, void *buf)
{
    (void)bd;
    u8 *out = buf;
    u32 per = 32768 / N.lsz;                     /* sectors per command */
    while (count) {
        u32 n = count > per ? per : count;
        if (lba >= N.lbas || n > N.lbas - lba) return -1;
        u32 bytes = n * N.lsz, pages = (bytes + 4095) / 4096;
        u32 c[16] = { 0x02, N.nsid };
        c[6] = (u32)N.bounce;
        if (pages == 2) c[8] = (u32)N.bounce + 4096;
        else if (pages > 2) {
            for (u32 k = 1; k < pages; k++) { N.prpl[(k - 1) * 2] = (u32)N.bounce + k * 4096; N.prpl[(k - 1) * 2 + 1] = 0; }
            c[8] = (u32)N.prpl;
        }
        c[10] = lba; c[11] = 0; c[12] = n - 1;
        if (cmd(&N.io, c)) return -1;
        memcpy(out, N.bounce, bytes);
        out += bytes; lba += n; count -= n;
    }
    return 0;
}
static int n_write(struct block_dev *bd, unsigned lba, unsigned count, void *buf)
{ (void)bd; (void)lba; (void)count; (void)buf; return -1; }   /* read-only */
static int n_sync(struct block_dev *bd) { (void)bd; return 0; }

static int wait_rdy(int want, u32 ms)
{
    u32 t0 = K->ms();
    while ((rd32(N.r, CSTS) & 1) != (u32)want) {
        if (rd32(N.r, CSTS) & 2) return -2;     /* fatal status */
        if (K->ms() - t0 > ms) return -1;
    }
    return 0;
}

int drv_main(char *st, int max)
{
    kdrv_pci_t p;
    if (!d_find_class(0x010802, 0, &p)) { d_cat(st, max, "no NVMe SSD"); return 0; }
    if (K->pci_claim(&p) < 0) { d_cat(st, max, "SSD already has a driver"); return 0; }
    u32 bar = K->pci_bar(&p, 0);
    if (!bar) { d_cat(st, max, "SSD registers out of reach"); return -1; }
    K->pci_wr(&p, 4, (K->pci_rd(&p, 4) | 0x6) & ~0x400u);
    N.r = (volatile u8 *)bar;
    u32 caplo = rd32(N.r, CAP), caphi = rd32(N.r, CAP + 4);
    N.dstrd = caphi & 0xF;
    u32 to = ((caplo >> 24) & 0xFF) * 500 + 500;
    if (((caphi >> 16) & 0xF) > 0) { d_cat(st, max, "SSD needs pages bigger than 4 KB"); return -1; }

    wr32(N.r, CC, rd32(N.r, CC) & ~1u);
    if (wait_rdy(0, to)) { d_cat(st, max, "SSD did not stop"); return -1; }
    N.aq.sq = K->dma_alloc(QN * 64, 4096); N.aq.cq = K->dma_alloc(QN * 16, 4096);
    N.io.sq = K->dma_alloc(QN * 64, 4096); N.io.cq = K->dma_alloc(QN * 16, 4096);
    N.buf = K->dma_alloc(4096, 4096); N.bounce = K->dma_alloc(32768, 4096); N.prpl = K->dma_alloc(4096, 4096);
    if (!N.aq.sq || !N.aq.cq || !N.io.sq || !N.io.cq || !N.buf || !N.bounce || !N.prpl) { d_cat(st, max, "out of memory"); return -1; }
    N.aq.phase = N.io.phase = 1; N.aq.qid = 0; N.io.qid = 1;
    wr32(N.r, AQA, (QN - 1) << 16 | (QN - 1));
    wr32(N.r, ASQ, (u32)N.aq.sq); wr32(N.r, ASQ + 4, 0);
    wr32(N.r, ACQ, (u32)N.aq.cq); wr32(N.r, ACQ + 4, 0);
    wr32(N.r, CC, 1 | (6u << 16) | (4u << 20));          /* enable, 64 B SQ, 16 B CQ entries */
    if (wait_rdy(1, to)) { d_cat(st, max, "SSD did not start"); return -1; }

    u32 c[16] = { 0x06, 0 };                              /* identify controller */
    c[6] = (u32)N.buf; c[10] = 1;
    if (cmd(&N.aq, c)) { d_cat(st, max, "identify failed"); return -1; }
    for (int k = 0; k < 40; k++) N.model[k] = (char)N.buf[24 + k];
    N.model[40] = 0;
    for (int k = 39; k >= 0 && (N.model[k] == ' ' || !N.model[k]); k--) N.model[k] = 0;

    N.nsid = 1;
    u32 ci[16] = { 0x06, 1 };                             /* identify namespace 1 */
    ci[6] = (u32)N.buf; ci[10] = 0;
    if (cmd(&N.aq, ci)) { d_cat(st, max, "no namespace 1"); return -1; }
    u32 *ns = (u32 *)N.buf;
    u32 nsze_lo = ns[0], nsze_hi = ns[1];
    u32 fmt = N.buf[26] & 0xF;
    u32 lbads = (ns[(128 + fmt * 4) / 4] >> 16) & 0xFF;
    N.lsz = 1u << lbads;
    N.lbas = nsze_hi ? 0xFFFFFFFFu : nsze_lo;
    if (N.lsz < 512 || N.lsz > 4096) { d_cat(st, max, "unusual sector size"); return -1; }

    u32 cq[16] = { 0x05, 0 };                             /* I/O completion queue 1 */
    cq[6] = (u32)N.io.cq; cq[10] = (QN - 1) << 16 | 1; cq[11] = 1;
    u32 sq[16] = { 0x01, 0 };                             /* I/O submission queue 1 */
    sq[6] = (u32)N.io.sq; sq[10] = (QN - 1) << 16 | 1; sq[11] = 1u << 16 | 1;
    if (cmd(&N.aq, cq) || cmd(&N.aq, sq)) { d_cat(st, max, "could not create the I/O queues"); return -1; }

    K->block_register("nvme0", N.lsz, N.lbas, &N, n_read, n_write, n_sync);
    d_cat(st, max, N.model);
    d_cat(st, max, " ");
    u32 mb = N.lbas / (1048576 / N.lsz);
    if (mb >= 10240) { d_num(st, max, mb / 1024); d_cat(st, max, " GB"); } else { d_num(st, max, mb); d_cat(st, max, " MB"); }
    d_cat(st, max, " (read-only)");
    K->log("nvme: %s, %u x %u bytes (read-only)", N.model, N.lbas, N.lsz);
    return 1;
}
