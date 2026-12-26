/* usbmsc.c -- USB Mass Storage, Bulk-Only Transport and SCSI block I/O.
 * This is real synchronous device I/O, not a RAM-disk emulation. */
#include "usb.h"
#include "block.h"

#define MSC_MAX 2
#define CBW_SIG 0x43425355u
#define CSW_SIG 0x53425355u

typedef struct {
    int used;
    usb_dev_t *ud;
    u8 iface, ep_in, ep_out;
    u16 mps_in, mps_out;
    u32 tag;
    int busy;
    int sync_state;                 /* 0 = unknown, 1 = supported, 2 = no cache command */
    block_dev_t *block;
} msc_t;

static msc_t msc_devices[MSC_MAX];

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static u32 get32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static void put_be32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}
static u32 get_be32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static int bot(msc_t *m, const u8 *cdb, int cdb_len, void *data, u32 len, int in)
{
    usb_dev_t *ud = m->ud;
    usb_hc_t *hc = ud->hc;
    if (!hc->bulk || cdb_len < 1 || cdb_len > 16) return -1;

    u8 cbw[31], csw[13];
    memset(cbw, 0, sizeof cbw);
    put32(cbw, CBW_SIG);
    u32 tag = ++m->tag;
    put32(cbw + 4, tag);
    put32(cbw + 8, len);
    cbw[12] = in ? 0x80 : 0;
    cbw[13] = 0;                         /* LUN 0 */
    cbw[14] = (u8)cdb_len;
    memcpy(cbw + 15, cdb, (u32)cdb_len);

    if (hc->bulk(ud, m->ep_out, m->mps_out, cbw, sizeof cbw, 0, 2000) != (int)sizeof cbw)
        return -1;
    int data_ok = 1;
    if (len) {
        int moved = hc->bulk(ud, in ? m->ep_in : m->ep_out,
                             in ? m->mps_in : m->mps_out, data, len, in, 5000);
        if (moved != (int)len) data_ok = 0;
    }
    /* Even after a short data stage, consume the CSW when the device offers
     * one; otherwise the next command would mistake it for a new response. */
    memset(csw, 0, sizeof csw);
    if (hc->bulk(ud, m->ep_in, m->mps_in, csw, sizeof csw, 1, 2000) != (int)sizeof csw)
        return -1;
    if (get32(csw) != CSW_SIG || get32(csw + 4) != tag) return -1;
    if (!data_ok) return -1;
    if (get32(csw + 8) != 0) return -1;
    /* A CHECK CONDITION is a completed BOT transaction, not a cable or
     * controller failure.  The sync path may issue REQUEST SENSE to find out
     * whether this device simply has no SYNCHRONIZE CACHE command. */
    if (csw[12] != 0) return -2;
    return 0;
}

static int msc_simple(msc_t *m, u8 command)
{
    u8 cdb[10];
    memset(cdb, 0, sizeof cdb);
    cdb[0] = command;
    return bot(m, cdb, 10, NULL, 0, 0);
}

static int msc_capacity(msc_t *m, u32 *sectors, u32 *sector_size)
{
    u8 cdb[10], data[8];
    memset(cdb, 0, sizeof cdb); memset(data, 0, sizeof data);
    cdb[0] = 0x25;                       /* READ CAPACITY(10) */
    if (bot(m, cdb, 10, data, sizeof data, 1) < 0) return -1;
    u32 last = get_be32(data), bsz = get_be32(data + 4);
    if (last == 0xFFFFFFFFu || !bsz || bsz > 65536) return -1;
    *sectors = last + 1;
    *sector_size = bsz;
    return 0;
}

static int msc_block_io(block_dev_t *d, u32 lba, u32 count, void *buffer, int write)
{
    msc_t *m = (msc_t *)d->driver;
    if (!m || !m->used || !count || count > 0xFFFFu) return -1;
    while (m->busy) task_yield();
    m->busy = 1;
    u8 cdb[10];
    memset(cdb, 0, sizeof cdb);
    cdb[0] = write ? 0x2A : 0x28;        /* WRITE(10) / READ(10) */
    put_be32(cdb + 2, lba);
    cdb[7] = (u8)(count >> 8); cdb[8] = (u8)count;
    int r = bot(m, cdb, 10, buffer, count * d->sector_size, !write);
    m->busy = 0;
    return r;
}
static int msc_read(block_dev_t *d, u32 lba, u32 count, void *buffer)
{ return msc_block_io(d, lba, count, buffer, 0); }
static int msc_write(block_dev_t *d, u32 lba, u32 count, void *buffer)
{ return msc_block_io(d, lba, count, buffer, 1); }
static int msc_sense(msc_t *m, int *key, int *asc, int *ascq)
{
    u8 cdb[6], data[18];
    memset(cdb, 0, sizeof cdb);
    memset(data, 0, sizeof data);
    cdb[0] = 0x03;                       /* REQUEST SENSE */
    cdb[4] = sizeof data;
    if (bot(m, cdb, 6, data, sizeof data, 1) < 0) return -1;
    int response = data[0] & 0x7F;
    if ((response == 0x70 || response == 0x71)) {
        *key = data[2] & 15; *asc = data[12]; *ascq = data[13];
        return 0;
    }
    if (response == 0x72 || response == 0x73) {
        *key = data[1] & 15; *asc = data[2]; *ascq = data[3];
        return 0;
    }
    return -1;
}

static int msc_sync(block_dev_t *d)
{
    msc_t *m = (msc_t *)d->driver;
    if (!m || !m->used) return -1;
    if (m->sync_state == 2) return 0;
    while (m->busy) task_yield();
    m->busy = 1;
    int r = msc_simple(m, 0x35);         /* SYNCHRONIZE CACHE(10) */
    if (r == 0) m->sync_state = 1;
    if (r == -2) {
        /* Many small flash devices reject an optional cache-flush command
         * with ILLEGAL REQUEST.  Only those explicit sense values select the
         * no-cache path.  pstore still writes the authenticating header last
         * and reads back the complete slot, so a real write/transport/sense
         * failure remains fatal and is never reported as a successful save. */
        int key = -1, asc = -1, ascq = -1;
        if (msc_sense(m, &key, &asc, &ascq) == 0 && key == 5 &&
            (asc == 0x20 || asc == 0x24 || asc == 0x26)) {
            (void)ascq;
            m->sync_state = 2;
            r = 0;
        } else r = -1;
    }
    m->busy = 0;
    return r;
}

int usb_msc_attach(usb_dev_t *ud, u8 iface, u8 ep_in, u8 ep_out,
                   u16 mps_in, u16 mps_out)
{
    if (!ud || !ud->hc || !ud->hc->bulk || !ep_in || !ep_out) return -1;
    msc_t *m = NULL;
    int index = 0;
    for (int i = 0; i < MSC_MAX; i++) if (!msc_devices[i].used) { m = &msc_devices[i]; index = i; break; }
    if (!m) return -1;
    memset(m, 0, sizeof *m);
    m->used = 1;
    m->ud = ud;
    m->iface = iface; m->ep_in = ep_in; m->ep_out = ep_out;
    m->mps_in = mps_in; m->mps_out = mps_out;

    if (msc_simple(m, 0x00) < 0) { m->used = 0; return -1; }
    u32 sectors = 0, bsz = 0;
    if (msc_capacity(m, &sectors, &bsz) < 0) { m->used = 0; return -1; }
    char name[16] = "usb0";
    name[3] = (char)('0' + index);
    int id = block_register(name, bsz, sectors, m, msc_read, msc_write, msc_sync);
    if (id < 0) { m->used = 0; return -1; }
    for (int i = 0; i < block_count(); i++) {
        block_dev_t *d = block_at(i);
        if (d && d->driver == m) { m->block = d; break; }
    }
    if (!m->block) { m->used = 0; return -1; }
    return 0;
}

void usb_msc_detach(usb_dev_t *ud)
{
    for (int i = 0; i < MSC_MAX; i++) {
        msc_t *m = &msc_devices[i];
        if (!m->used || m->ud != ud) continue;
        if (m->block) block_unregister(m->block);
        m->block = NULL;
        m->used = 0;
    }
}
