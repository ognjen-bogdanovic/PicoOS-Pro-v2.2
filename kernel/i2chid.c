#include "pico.h"
#include <touchpad.h>
#include <aml.h>

/* ---- I2C-HID touchpad / touchscreen --------------------------------------
 *
 * Almost every modern laptop wires its touchpad to an I2C bus inside the
 * chipset and speaks "HID over I2C" to it. PS/2 and USB do not reach it, so
 * without this file there is no pointer on such a laptop. What it does:
 *
 *   1. CONTROLLERS. Synopsys DesignWare I2C blocks are found two ways:
 *        - on PCI (Intel LPSS: Skylake and newer, class 0x11/0x0C),
 *        - from ACPI as plain memory-mapped devices (AMD: AMDI0010/AMDI0510,
 *          Intel Baytrail/Haswell/Broadwell and the "hidden PCI" Intel
 *          chipsets). The AML scanner (aml.c) reads their MMIO base.
 *      The bus timing (SSCN/FMCN counts) comes from ACPI when it is there.
 *   2. DEVICES. ACPI says which device is the touchpad: HID-over-I2C devices
 *      carry the I2cSerialBus resource with slave address, speed and the path
 *      of the controller. Only when ACPI gives nothing (no tables, or an
 *      AML construct the scanner does not follow) are the usual addresses
 *      probed blind, as the first version of this driver did.
 *   3. THE DEVICE. Power on, reset, wait for the reset acknowledgement, read
 *      the HID descriptor and the report descriptor, find where buttons and
 *      contacts sit, and switch a Windows-Precision-Touchpad into its
 *      multi-touch mode (Input Mode feature report).
 *   4. REPORTS. Polled from the timer tick (the interrupt line is a GPIO that
 *      only ACPI AML knows how to route). Multi-touch contacts go to the
 *      gesture engine (touchpad.c); a device in plain mouse mode goes straight
 *      to the mouse layer.
 *
 * Everything is bounded: a missing or misbehaving bus costs milliseconds at
 * boot and nothing afterwards. `touchpad` in the shell prints what was found
 * and why anything was skipped.
 */

#define DW_CON          0x00
#define DW_TAR          0x04
#define DW_DATA_CMD     0x10
#define DW_SS_HCNT      0x14
#define DW_SS_LCNT      0x18
#define DW_FS_HCNT      0x1C
#define DW_FS_LCNT      0x20
#define DW_INTR_MASK    0x30
#define DW_RAW_INTR     0x34
#define DW_RX_TL        0x38
#define DW_TX_TL        0x3C
#define DW_CLR_INTR     0x40
#define DW_CLR_TX_ABRT  0x54
#define DW_ENABLE       0x6C
#define DW_STATUS       0x70
#define DW_SDA_HOLD     0x7C
#define DW_ENABLE_STAT  0x9C
#define DW_COMP_VERSION 0xF8
#define DW_COMP_TYPE    0xFC
#define DW_COMP_MAGIC   0x44570140u

#define ST_MST_ACTIVITY 0x20
#define ST_RFNE         0x08
#define ST_TFE          0x04
#define ST_TFNF         0x02
#define RAW_TX_ABRT     0x40

typedef struct {
    volatile u8 *base;
    u16  ss_h, ss_l, fm_h, fm_l;        /* clock counts from ACPI; 0 = use the defaults */
    u16  sda_hold;
    u8   slow_bus;                      /* a device on it is rated for 100 kHz only */
    u8   pci, bus, dev, fn;             /* where PCI found it */
    char path[44];                      /* ACPI path, "" if unknown */
    char how[16];                       /* "pci" / "acpi" */
} dw_t;

#define MAX_DW   8
static dw_t dw[MAX_DW];
static int  ndw;

/* Every register access goes through these two macros so that the host tests
 * (tests/touchpad_host) can stand a model of the chip behind them. */
#ifndef MMIO_R32
#define MMIO_R32(p)    (*(volatile u32 *)(p))
#define MMIO_W32(p, v) (*(volatile u32 *)(p) = (v))
#endif
static u32  r32(dw_t *c, u32 o)          { return MMIO_R32(c->base + o); }
static void w32(dw_t *c, u32 o, u32 v)   { MMIO_W32(c->base + o, v); }

static int dw_enable(dw_t *c, int on)
{
    w32(c, DW_ENABLE, (u32)on);
    for (int i = 0; i < 20000; i++) {
        if ((int)(r32(c, DW_ENABLE_STAT) & 1) == on) return 1;
        io_wait();
    }
    return 0;
}

static int dw_setup(dw_t *c)
{
    if (!dw_enable(c, 0)) return 0;
    w32(c, DW_INTR_MASK, 0);
    /* master, restart enabled, slave disabled, 7-bit addressing;
     * fast mode unless something on the bus is only rated for standard mode */
    w32(c, DW_CON, 0x01 | ((c->slow_bus ? 1u : 2u) << 1) | 0x20 | 0x40);
    /* Without ACPI's numbers the input clock is a guess (100-150 MHz on these
     * chipsets): these defaults land at 290-430 kHz. With them it is exact. */
    w32(c, DW_SS_HCNT, c->ss_h ? c->ss_h : 532);
    w32(c, DW_SS_LCNT, c->ss_l ? c->ss_l : 625);
    w32(c, DW_FS_HCNT, c->fm_h ? c->fm_h : 120);
    w32(c, DW_FS_LCNT, c->fm_l ? c->fm_l : 230);
    if (c->sda_hold && r32(c, DW_COMP_VERSION) >= 0x3131312Au)   /* register exists from v1.11a on */
        w32(c, DW_SDA_HOLD, c->sda_hold);
    w32(c, DW_RX_TL, 0);      w32(c, DW_TX_TL, 0);
    return 1;
}

/* One I2C transaction: write wlen bytes, then (repeated start) read rlen.
 * Returns 0 on success, -1 on NACK or timeout. */
static int dw_xfer(dw_t *c, u8 addr, const u8 *w, int wlen, u8 *r, int rlen)
{
    if (!dw_enable(c, 0)) return -1;
    w32(c, DW_TAR, addr);
    if (!dw_enable(c, 1)) return -1;
    (void)r32(c, DW_CLR_INTR);

    int txw = 0, txr = 0, rx = 0;
    int guard = 80000;
    while (txw < wlen || txr < rlen || rx < rlen) {
        if (--guard == 0) goto fail;
        if (r32(c, DW_RAW_INTR) & RAW_TX_ABRT) goto fail;

        while ((txw < wlen || txr < rlen) && (r32(c, DW_STATUS) & ST_TFNF)) {
            u32 cmd;
            if (txw < wlen) {
                cmd = w[txw++];
                if (txw == wlen && rlen == 0) cmd |= 0x200;            /* STOP */
            } else {
                cmd = 0x100;                                           /* READ */
                if (txr == 0 && wlen > 0) cmd |= 0x400;                /* RESTART */
                txr++;
                if (txr == rlen) cmd |= 0x200;                         /* STOP */
            }
            w32(c, DW_DATA_CMD, cmd);
        }
        while ((r32(c, DW_STATUS) & ST_RFNE) && rx < rlen)
            r[rx++] = (u8)(r32(c, DW_DATA_CMD) & 0xFF);
    }
    /* let the STOP go out, and catch a NACK on the very last byte */
    for (int i = 0; i < 20000; i++) {
        if (r32(c, DW_RAW_INTR) & RAW_TX_ABRT) goto fail;
        if (!(r32(c, DW_STATUS) & ST_MST_ACTIVITY) && (r32(c, DW_STATUS) & ST_TFE)) break;
        io_wait();
    }
    if (r32(c, DW_RAW_INTR) & RAW_TX_ABRT) goto fail;
    return 0;
fail:
    (void)r32(c, DW_CLR_TX_ABRT);
    (void)r32(c, DW_CLR_INTR);
    dw_enable(c, 0);
    return -1;
}

/* ---- diagnostics: a small log the `touchpad` command prints --------------- */
static char logbuf[2048];
static int  loglen;
static void lg(const char *s)
{
    while (*s && loglen < (int)sizeof logbuf - 1) logbuf[loglen++] = *s++;
    logbuf[loglen] = 0;
}
static void lgn(u32 v, int base)
{
    char t[16];
    utoa(v, t, base);
    lg(t);
}
static void lgx(u32 v) { lg("0x"); lgn(v, 16); }


/* ---- HID report descriptor ------------------------------------------------
 * Not a full HID parser: enough to find the buttons, the relative axes of a
 * mouse-mode device, and for a multi-touch pad every finger slot (tip,
 * confidence, contact id, X, Y), the contact count and the feature report
 * that switches the pad into multi-touch mode. */
enum { F_BTN1, F_BTN2, F_BTN3, F_RX, F_RY, F_RWHEEL, F_AX, F_AY, F_TIP, F_CONF, F_CID, F_CCOUNT,
       F_FMODE, F_FSURF, F_FBTN };

#define MAX_SLOTS  10
#define MAX_FIELDS 96

typedef struct {
    u8  kind, rid, size, sign, slot, rlen;
    u16 bitpos;
    i32 lmin, lmax;
    i32 mm;                     /* physical length in mm of the axis range, 0 = unknown */
} field_t;

typedef struct {
    dw_t *c;
    u8    addr;
    u16   cmd_reg, data_reg, in_reg, in_max;
    u16   vid, pid;
    int   nf;
    field_t f[MAX_FIELDS];
    int   has_rid;
    int   have_rel, have_abs;
    int   nslots, is_pad, is_screen, has_btn2;
    int   xmin, xmax, ymin, ymax, w_mm, h_mm;
    int   in_size;               /* bytes to read per poll */
    int   rep_bytes;             /* largest input report the descriptor declares, with id */
    int   slow, off;             /* self-protection: polls that took too long */
    int   dead_polls, ever;
    int   mode_ptp;              /* switched to multi-touch reporting */
    u32   n_reports, n_frames, n_mouse, n_err;
    int   acc_n, acc_remaining;  /* multi-report frames (more fingers than one report holds) */
    u32   acc_ts;
    tp_contact_t acc[MAX_SLOTS];
    tp_t  tp;
} hid_t;

#define MAX_HID 3
static hid_t hid[MAX_HID];
static int   nhid;
static int   n_controllers;
static int   polling_on;

static u32 getbits(const u8 *d, int len, int bitpos, int size)
{
    u32 v = 0;
    for (int i = 0; i < size && i < 32; i++) {
        int b = bitpos + i;
        if ((b >> 3) >= len) break;
        if (d[b >> 3] & (1u << (b & 7))) v |= 1u << i;
    }
    return v;
}
static i32 sext(u32 v, int size)
{
    if (size >= 32 || size <= 0) return (i32)v;
    if (v & (1u << (size - 1))) v |= ~0u << size;
    return (i32)v;
}
static void setbits(u8 *d, int len, int bitpos, int size, u32 v)
{
    for (int i = 0; i < size && i < 32; i++) {
        int b = bitpos + i;
        if ((b >> 3) >= len) break;
        if (v & (1u << i)) d[b >> 3] |= (u8)(1u << (b & 7));
        else d[b >> 3] &= (u8)~(1u << (b & 7));
    }
}

/* Length of an axis in mm from HID physical range, unit and unit exponent. */
static i32 phys_mm(i32 pmin, i32 pmax, u32 unit, u32 uexp)
{
    i32 span = pmax - pmin;
    if (span <= 0) return 0;
    int sys = unit & 0xF, lenexp = (unit >> 4) & 0xF;
    if (lenexp != 1 || (sys != 1 && sys != 3)) return 0;
    int e = (int)(uexp & 0xF); if (e > 7) e -= 16;
    i32 v = span;
    int k = e + (sys == 1 ? 1 : 0);              /* cm -> mm is x10; inch -> mm is x25.4 */
    if (sys == 3) { v *= 254; k = e - 1; }
    while (k > 0 && v < 100000000) { v *= 10; k--; }
    while (k < 0 && v > 0)         { v /= 10; k++; }
    return v;
}

static void addfield(hid_t *h, int kind, int rid, int bitpos, int size, i32 lmin, i32 lmax, int slot, i32 mm)
{
    if (h->nf >= MAX_FIELDS) return;
    field_t *f = &h->f[h->nf++];
    f->kind = (u8)kind; f->rid = (u8)rid; f->size = (u8)size; f->slot = (u8)slot; f->rlen = 0;
    f->sign = lmin < 0; f->bitpos = (u16)bitpos; f->lmin = lmin; f->lmax = lmax; f->mm = mm;
    if (kind == F_RX || kind == F_RY || kind == F_RWHEEL) h->have_rel = 1;
    if (kind == F_AX || kind == F_AY) h->have_abs = 1;
}

/* Walks the descriptor. Pure function over a byte array: easy to test. */
static void i2chid_parse(hid_t *h, const u8 *d, int len)
{
    u32 up = 0;
    i32 lmin = 0, lmax = 0, pmin = 0, pmax = 0;
    u32 unit = 0, uexp = 0;
    u32 rsize = 0, rcount = 0, rid = 0;
    u32 usages[48]; int nus = 0;
    u32 umin = 0, umax = 0; int have_range = 0;
    static u16 bitpos[256], fbit[256];
    struct { int prev_slot; } stack[8]; int sp = 0;
    int cur_slot = 255;

    for (int i = 0; i < 256; i++) bitpos[i] = fbit[i] = 0;
    h->nf = 0; h->has_rid = 0; h->have_rel = h->have_abs = 0; h->rep_bytes = 0;
    h->nslots = h->is_pad = h->is_screen = h->has_btn2 = 0;
    h->xmin = h->xmax = h->ymin = h->ymax = h->w_mm = h->h_mm = 0;

    int i = 0;
    while (i < len) {
        u8 b = d[i];
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = b >> 4;
        if (b == 0xFE) { i += 3 + (i + 1 < len ? d[i + 1] : 0); continue; }   /* long item */
        if (i + 1 + sz > len) break;
        u32 uv = 0;
        for (int k = 0; k < sz; k++) uv |= (u32)d[i + 1 + k] << (8 * k);
        i32 sv = sz == 0 ? 0 : sext(uv, sz * 8);
        i += 1 + sz;

        if (type == 1) {                                        /* global */
            switch (tag) {
            case 0: up = uv; break;
            case 1: lmin = sv; break;
            case 2: lmax = lmin < 0 ? sv : (i32)uv; break;
            case 3: pmin = sv; break;
            case 4: pmax = pmin < 0 ? sv : (i32)uv; break;
            case 5: uexp = uv; break;
            case 6: unit = uv; break;
            case 7: rsize = uv; break;
            case 8: rid = uv & 0xFF; h->has_rid = 1; break;
            case 9: rcount = uv; break;
            }
        } else if (type == 2) {                                 /* local */
            switch (tag) {
            case 0: if (nus < 48) usages[nus++] = uv; break;
            case 1: umin = uv; have_range = 1; break;
            case 2: umax = uv; have_range = 1; break;
            }
        } else if (type == 0) {                                 /* main */
            if (tag == 10) {                                    /* Collection */
                u32 us = nus ? usages[0] : 0;
                if (sp < 8) { stack[sp].prev_slot = cur_slot; sp++; }
                if (up == 0x0D && us == 0x22) {                 /* a finger */
                    cur_slot = h->nslots < MAX_SLOTS ? h->nslots++ : 255;
                } else if (sp == 1 && uv == 1) {                /* top-level application */
                    if (up == 0x0D && us == 0x05) h->is_pad = 1;
                    if (up == 0x0D && us == 0x04) h->is_screen = 1;
                }
            } else if (tag == 12) {                             /* End collection */
                if (sp > 0) { sp--; cur_slot = stack[sp].prev_slot; }
            } else if (tag == 8 || tag == 11) {                 /* Input / Feature */
                int feature = tag == 11;
                int constant = uv & 1, relative = (uv >> 2) & 1;
                u16 *bp0 = feature ? &fbit[rid & 255] : &bitpos[rid & 255];
                for (u32 n = 0; n < rcount && n < 256; n++) {
                    int bp = *bp0 + (int)(n * rsize);
                    u32 us = 0; int hasu = 0;
                    if (nus > 0) { us = usages[n < (u32)nus ? n : (u32)nus - 1]; hasu = 1; }
                    else if (have_range) { us = umin + n; hasu = 1; }
                    if (constant || !hasu) continue;
                    if (feature) {
                        if (up == 0x0D && us == 0x52) addfield(h, F_FMODE, (int)rid, bp, (int)rsize, lmin, lmax, 255, 0);
                        else if (up == 0x0D && us == 0x57) addfield(h, F_FSURF, (int)rid, bp, (int)rsize, lmin, lmax, 255, 0);
                        else if (up == 0x0D && us == 0x58) addfield(h, F_FBTN, (int)rid, bp, (int)rsize, lmin, lmax, 255, 0);
                        continue;
                    }
                    if (up == 0x09 && us >= 1 && us <= 3)
                        addfield(h, F_BTN1 + (int)us - 1, (int)rid, bp, (int)rsize, lmin, lmax, 255, 0);
                    else if (up == 0x01 && us == 0x30)
                        addfield(h, relative ? F_RX : F_AX, (int)rid, bp, (int)rsize, lmin, lmax, cur_slot, phys_mm(pmin, pmax, unit, uexp));
                    else if (up == 0x01 && us == 0x31)
                        addfield(h, relative ? F_RY : F_AY, (int)rid, bp, (int)rsize, lmin, lmax, cur_slot, phys_mm(pmin, pmax, unit, uexp));
                    else if (up == 0x01 && us == 0x38 && relative)
                        addfield(h, F_RWHEEL, (int)rid, bp, (int)rsize, lmin, lmax, 255, 0);
                    else if (up == 0x0D && us == 0x42) addfield(h, F_TIP,  (int)rid, bp, (int)rsize, lmin, lmax, cur_slot, 0);
                    else if (up == 0x0D && us == 0x47) addfield(h, F_CONF, (int)rid, bp, (int)rsize, lmin, lmax, cur_slot, 0);
                    else if (up == 0x0D && us == 0x51) addfield(h, F_CID,  (int)rid, bp, (int)rsize, lmin, lmax, cur_slot, 0);
                    else if (up == 0x0D && us == 0x54) addfield(h, F_CCOUNT, (int)rid, bp, (int)rsize, lmin, lmax, 255, 0);
                }
                *bp0 = (u16)(*bp0 + rcount * rsize);
                if (!feature) {
                    int bytes = ((int)bitpos[rid & 255] + 7) / 8 + (h->has_rid ? 1 : 0);
                    if (bytes > h->rep_bytes) h->rep_bytes = bytes;
                }
            }
            if (tag == 8 || tag == 9 || tag == 11 || tag == 10 || tag == 12) {
                nus = 0; have_range = 0; umin = umax = 0;       /* locals end at a main item */
            }
        }
    }

    /* Windows descriptors also use "Finger" collections in the configuration
     * block; only slots that carry contact data count */
    {   int top = -1;
        for (int k = 0; k < h->nf; k++) {
            int kd = h->f[k].kind;
            if ((kd == F_AX || kd == F_AY || kd == F_TIP || kd == F_CONF || kd == F_CID) &&
                h->f[k].slot < MAX_SLOTS && (int)h->f[k].slot > top) top = h->f[k].slot;
        }
        h->nslots = top + 1;
    }
    /* a pad that reports one contact without finger collections: that is slot 0 */
    if (h->nslots == 0 && h->have_abs) {
        for (int k = 0; k < h->nf; k++)
            if (h->f[k].kind == F_AX || h->f[k].kind == F_AY || h->f[k].kind == F_TIP ||
                h->f[k].kind == F_CONF || h->f[k].kind == F_CID) h->f[k].slot = 0;
        h->nslots = 1;
    }
    /* separate hardware buttons: only those in the report that carries the contacts
     * (the mouse-emulation collection of a precision touchpad has its own buttons) */
    h->has_btn2 = 0;
    {   int crid = -1;
        for (int k = 0; k < h->nf; k++) if (h->f[k].kind == F_AX) { crid = h->f[k].rid; break; }
        for (int k = 0; k < h->nf; k++)
            if ((h->f[k].kind == F_BTN2 || h->f[k].kind == F_BTN3) && h->f[k].rid == crid) h->has_btn2 = 1;
    }
    /* axis ranges: the first X and Y fields */
    int gx = 0, gy = 0;
    for (int k = 0; k < h->nf; k++) {
        field_t *f = &h->f[k];
        if (f->kind == F_AX && !gx) { h->xmin = f->lmin; h->xmax = f->lmax; h->w_mm = f->mm; gx = 1; }
        if (f->kind == F_AY && !gy) { h->ymin = f->lmin; h->ymax = f->lmax; h->h_mm = f->mm; gy = 1; }
        if (f->kind >= F_FMODE) { int by = (fbit[f->rid] + 7) / 8; f->rlen = (u8)(by > 255 ? 255 : by); }
    }
}

/* ---- SET_REPORT (feature): the input-mode switch -------------------------- */
static int hid_set_feature(hid_t *h, int rid, const u8 *data, int len)
{
    u8 b[64]; int k = 0;
    int size = 2 + len + (rid ? 1 : 0);
    if (len < 1 || len > 40 || h->data_reg == 0) return -1;
    b[k++] = (u8)h->cmd_reg; b[k++] = (u8)(h->cmd_reg >> 8);
    b[k++] = (u8)(0x30 | (rid >= 15 ? 15 : rid));       /* report type 3 = feature, then the id */
    b[k++] = 0x03;                                      /* SET_REPORT */
    if (rid >= 15) b[k++] = (u8)rid;
    b[k++] = (u8)h->data_reg; b[k++] = (u8)(h->data_reg >> 8);
    b[k++] = (u8)size; b[k++] = (u8)(size >> 8);
    if (rid) b[k++] = (u8)rid;
    for (int i = 0; i < len; i++) b[k++] = data[i];
    return dw_xfer(h->c, h->addr, b, k, 0, 0);
}

/* ptp = 1: multi-touch (Windows Precision Touchpad) mode; 0: the pad's own mouse emulation */
static int hid_set_mode(hid_t *h, int ptp)
{
    int done = 0, rids[4], nr = 0;
    for (int i = 0; i < h->nf; i++) {
        if (h->f[i].kind < F_FMODE) continue;
        int seen = 0;
        for (int k = 0; k < nr; k++) if (rids[k] == h->f[i].rid) seen = 1;
        if (!seen && nr < 4) rids[nr++] = h->f[i].rid;
    }
    for (int k = 0; k < nr; k++) {
        u8 data[40]; int len = 0;
        for (int i = 0; i < h->nf; i++) if (h->f[i].rid == rids[k] && h->f[i].kind >= F_FMODE) len = h->f[i].rlen;
        if (len < 1 || len > 40) continue;
        for (int i = 0; i < len; i++) data[i] = 0;
        for (int i = 0; i < h->nf; i++) {
            field_t *f = &h->f[i];
            if (f->rid != rids[k] || f->kind < F_FMODE) continue;
            if (f->kind == F_FMODE) setbits(data, len, f->bitpos, f->size, ptp ? 3 : 0);
            else setbits(data, len, f->bitpos, f->size, 1);          /* surface + button switches on */
        }
        if (hid_set_feature(h, rids[k], data, len) == 0) done++;
    }
    return done;
}

/* ---- one input report -> pointer events ------------------------------------ */
static void submit_frame(hid_t *h, int btn)
{
    h->n_frames++;
    tp_frame(&h->tp, timer_ms(), h->acc, h->acc_n, btn);
}

static void deliver_abs(hid_t *h, int rid, const u8 *d, int dl, int btn)
{
    struct { int tip, conf, id, x, y, have; } s[MAX_SLOTS];
    int ccount = -1;
    for (int i = 0; i < MAX_SLOTS; i++) { s[i].tip = -1; s[i].conf = -1; s[i].id = -1; s[i].x = s[i].y = 0; s[i].have = 0; }

    for (int i = 0; i < h->nf; i++) {
        field_t *f = &h->f[i];
        if (f->rid != rid) continue;
        u32 raw = getbits(d, dl, f->bitpos, f->size);
        i32 v = f->sign ? sext(raw, f->size) : (i32)raw;
        int sl = f->slot;
        switch (f->kind) {
        case F_CCOUNT: ccount = (int)raw; break;
        case F_AX: if (sl < MAX_SLOTS) { s[sl].x = v - h->xmin; s[sl].have = 1; } break;
        case F_AY: if (sl < MAX_SLOTS) { s[sl].y = v - h->ymin; s[sl].have = 1; } break;
        case F_TIP:  if (sl < MAX_SLOTS) s[sl].tip = raw != 0; break;
        case F_CONF: if (sl < MAX_SLOTS) s[sl].conf = raw != 0; break;
        case F_CID:  if (sl < MAX_SLOTS) s[sl].id = (int)raw; break;
        }
    }

    u32 now = timer_ms();
    int take = h->nslots;
    if (ccount >= 0) {
        if (h->acc_remaining > 0 && ccount == 0 && (u32)(now - h->acc_ts) < 60) {
            take = h->nslots < h->acc_remaining ? h->nslots : h->acc_remaining;        /* continuation */
        } else {
            h->acc_n = 0; h->acc_remaining = ccount;                                     /* first report of a frame */
            take = h->nslots < ccount ? h->nslots : ccount;
        }
        h->acc_ts = now;
    } else {
        h->acc_n = 0;
    }
    for (int i = 0; i < take && i < MAX_SLOTS; i++) {
        if (!s[i].have && s[i].tip < 0) continue;
        int down = s[i].tip < 0 ? 1 : s[i].tip;
        if (!down || h->acc_n >= MAX_SLOTS) continue;
        h->acc[h->acc_n].id = s[i].id >= 0 ? s[i].id : i;
        h->acc[h->acc_n].x = s[i].x < 0 ? 0 : s[i].x;
        h->acc[h->acc_n].y = s[i].y < 0 ? 0 : s[i].y;
        h->acc[h->acc_n].palm = s[i].conf == 0;
        h->acc_n++;
    }
    if (ccount >= 0) {
        h->acc_remaining -= take;
        if (h->acc_remaining > 0) return;               /* the rest of the fingers come in the next report */
        h->acc_remaining = 0;
    }
    submit_frame(h, btn);
}

static void deliver(hid_t *h, const u8 *buf, int n)
{
    if (n < 3) return;
    int total = buf[0] | (buf[1] << 8);
    if (total <= 2 || total > n) return;
    h->ever = 1; h->dead_polls = 0; h->n_reports++;
    int rid = h->has_rid ? buf[2] : 0;
    const u8 *d = buf + (h->has_rid ? 3 : 2);
    int dl = total - (h->has_rid ? 3 : 2);
    if (dl <= 0) return;

    int dx = 0, dy = 0, wheel = 0, btn = 0, got_rel = 0, got_abs = 0;
    for (int i = 0; i < h->nf; i++) {
        field_t *f = &h->f[i];
        if (f->rid != rid) continue;
        u32 raw = getbits(d, dl, f->bitpos, f->size);
        i32 v = f->sign ? sext(raw, f->size) : (i32)raw;
        switch (f->kind) {
        case F_BTN1: if (raw) btn |= 1; break;
        case F_BTN2: if (raw) btn |= 2; break;
        case F_BTN3: if (raw) btn |= 4; break;
        case F_RX: dx = v; got_rel = 1; break;
        case F_RY: dy = v; got_rel = 1; break;
        case F_RWHEEL: wheel = v; break;
        case F_AX: case F_AY: got_abs = 1; break;
        }
    }
    if (got_rel) {                                   /* the pad's own mouse emulation */
        h->n_mouse++;
        mouse_feed(dx, dy, wheel, btn);
        return;
    }
    if (got_abs && h->have_abs) deliver_abs(h, rid, d, dl, btn);
}

/* ---- bring-up -------------------------------------------------------------- */
static const u8  probe_addr[] = { 0x15, 0x2C, 0x2A, 0x20, 0x10, 0x38, 0x5D, 0x14, 0x1A, 0x4A, 0x0E, 0x34,
                                  0x2D, 0x2E, 0x40, 0x1B, 0x44 };
static const u16 probe_reg[]  = { 0x0001, 0x0020, 0x0000 };

static int hid_descriptor(dw_t *c, u8 addr, u16 reg, u8 out[30])
{
    u8 w[2] = { (u8)reg, (u8)(reg >> 8) };
    if (dw_xfer(c, addr, w, 2, out, 30) < 0) return 0;
    return out[0] == 0x1E && out[1] == 0x00 && out[2] == 0x00 && out[3] == 0x01;
}

static u8 rdesc[1024];

/* 1 = a pointing device is up; 0 = nothing (more) to be had here; -1 = a HID
 * device answered but it is not a pointer (a keyboard, a sensor hub) */
static int hid_bring_up(dw_t *c, u8 addr, u16 reg)
{
    u8 d[30];
    int ok = 0;
    for (int t = 0; t < 3 && !ok; t++) { ok = hid_descriptor(c, addr, reg, d); if (!ok) sleep_ms(10); }
    if (!ok) return 0;
    if (nhid >= MAX_HID) { lg("  too many HID devices\n"); return 0; }
    for (int i = 0; i < nhid; i++) if (hid[i].c == c && hid[i].addr == addr) return 1;   /* already up */

    u16 rd_len   = (u16)(d[4]  | d[5]  << 8);
    u16 rd_reg   = (u16)(d[6]  | d[7]  << 8);
    u16 in_reg   = (u16)(d[8]  | d[9]  << 8);
    u16 in_max   = (u16)(d[10] | d[11] << 8);
    u16 cmd_reg  = (u16)(d[16] | d[17] << 8);
    u16 data_reg = (u16)(d[18] | d[19] << 8);
    u16 vid = (u16)(d[20] | d[21] << 8), pid = (u16)(d[22] | d[23] << 8);
    if (rd_len < 8 || rd_len > sizeof rdesc || in_max < 3 || in_max > 512) {
        lg("  HID descriptor at addr "); lgx(addr); lg(" has unusable sizes\n");
        return 0;
    }

    /* power on, reset, then wait for the device to say it is done (a 2-byte
     * zero-length report). Some touchpads need most of a second. */
    u8 pw[4] = { (u8)cmd_reg, (u8)(cmd_reg >> 8), 0x00, 0x08 };
    u8 rs[4] = { (u8)cmd_reg, (u8)(cmd_reg >> 8), 0x00, 0x01 };
    (void)dw_xfer(c, addr, pw, 4, 0, 0);
    sleep_ms(10);
    (void)dw_xfer(c, addr, rs, 4, 0, 0);
    sleep_ms(100);
    for (int t = 0; t < 40; t++) {
        u8 ack[4] = { 0xFF, 0xFF, 0, 0 };
        if (dw_xfer(c, addr, 0, 0, ack, 2) == 0) break;
        sleep_ms(25);
    }

    u8 w[2] = { (u8)rd_reg, (u8)(rd_reg >> 8) };
    int got = -1;
    for (int t = 0; t < 3 && got < 0; t++) { got = dw_xfer(c, addr, w, 2, rdesc, rd_len); if (got < 0) sleep_ms(20); }
    if (got < 0) { lg("  report descriptor unreadable at addr "); lgx(addr); lg("\n"); return 0; }

    hid_t *h = &hid[nhid];
    for (unsigned i = 0; i < sizeof *h; i++) ((u8 *)h)[i] = 0;
    h->c = c; h->addr = addr; h->cmd_reg = cmd_reg; h->data_reg = data_reg; h->in_reg = in_reg; h->in_max = in_max;
    h->vid = vid; h->pid = pid;
    i2chid_parse(h, rdesc, rd_len);
    if (!h->have_rel && !h->have_abs) {
        lg("  device at "); lgx(addr); lg(" (vendor "); lgx(vid); lg(") is HID but not a pointer\n");
        return -1;
    }
    /* read only what a report can be (plus the 2-byte length), not the device's
     * worst-case maximum: every byte costs bus time while interrupts are off */
    h->in_size = h->rep_bytes + 2;
    if (h->in_size < 6) h->in_size = 6;
    if (h->in_size > in_max) h->in_size = in_max;
    if (h->in_size > 96) h->in_size = 96;

    if (h->have_abs) {
        int xr = h->xmax - h->xmin, yr = h->ymax - h->ymin;
        if (xr < 16) xr = 4000;
        if (yr < 16) yr = 3000;
        tp_setup(&h->tp, xr, yr, h->w_mm, h->h_mm, !h->has_btn2, mouse_feed_raw);
        /* a Windows Precision Touchpad starts in mouse emulation; switch it to raw contacts */
        if (h->nslots >= 1 && hid_set_mode(h, 1) > 0) h->mode_ptp = 1;
    }
    lg("  up: addr "); lgx(addr); lg(" vendor "); lgx(vid); lg(":"); lgx(pid);
    lg(h->mode_ptp ? " multi-touch" : (h->have_rel ? " mouse-mode" : " absolute"));
    lg(", slots "); lgn((u32)h->nslots, 10);
    if (h->w_mm) { lg(", pad "); lgn((u32)h->w_mm, 10); lg("x"); lgn((u32)h->h_mm, 10); lg(" mm"); }
    lg(h->has_btn2 ? ", buttons" : (h->have_abs ? ", clickpad" : "")); lg("\n");
    nhid++;
    return 1;
}

static void pci_to_d0(const pci_dev_t *d)
{
    pci_write16(d->bus, d->dev, d->fn, 0x04, (u16)(pci_read16(d->bus, d->dev, d->fn, 0x04) | 0x2));
    if (!(pci_read32(d->bus, d->dev, d->fn, 0x04) & (1u << 20))) return;
    int at = (int)(pci_read32(d->bus, d->dev, d->fn, 0x34) & 0xFFu);
    for (int steps = 0; steps < 48 && at >= 0x40; steps++) {
        u32 cap = pci_read32(d->bus, d->dev, d->fn, (u8)at);
        if ((cap & 0xFF) == 0x01) {
            u16 pm = pci_read16(d->bus, d->dev, d->fn, (u8)(at + 4));
            if (pm & 3) pci_write16(d->bus, d->dev, d->fn, (u8)(at + 4), (u16)(pm & ~3u));
            return;
        }
        at = (int)((cap >> 8) & 0xFF);
    }
}

static char status_text[96] = "not probed";
const char *i2chid_status(void) { return status_text; }

static void add_text(char *dst, const char *s)
{
    size_t n = strlen(dst);
    while (*s && n + 1 < sizeof status_text) dst[n++] = *s++;
    dst[n] = 0;
}

/* ---- finding controllers ---------------------------------------------------- */
static int known_dw_hid(const char *s)
{
    static const char *const p[] = { "INT33C", "INT343", "INT34B", "8086", "AMDI00", "AMDI05", "AMD001", "HISI02A", "APMC0D0F", 0 };
    for (int i = 0; p[i]; i++) if (*s && !strncmp(s, p[i], strlen(p[i]))) return 1;
    return 0;
}

static int path_is_pci_child(const char *p)     /* "\_SB.PCI0.I2C1" or "\_SB.PC00.I2C1" */
{
    int dots = 0;
    for (const char *s = p; *s; s++) if (*s == '.') dots++;
    return dots == 2 && !strncmp(p, "\\_SB.P", 6) && p[6] == 'C';
}

static void dw_apply_acpi(dw_t *c, const aml_dev_t *a)
{
    for (int i = 0; i < 43 && a->path[i]; i++) c->path[i] = a->path[i];
    if (a->has_fm) { c->fm_h = a->fm[0]; c->fm_l = a->fm[1]; c->sda_hold = a->fm[2]; }
    if (a->has_ss) { c->ss_h = a->ss[0]; c->ss_l = a->ss[1]; }
}

static dw_t *dw_find_path(const char *path)
{
    for (int i = 0; i < ndw; i++) if (dw[i].path[0] && aml_path_eq(dw[i].path, path)) return &dw[i];
    return NULL;
}

static int probe_controller(dw_t *c, u8 addr, const u16 *regs, int nregs)
{
    for (int r = 0; r < nregs; r++) {
        int rc = hid_bring_up(c, addr, regs[r]);
        if (rc == 1) return 1;
        if (rc < 0) return 0;
    }
    return 0;
}

void i2chid_init(void)
{
    const aml_dev_t *ad; int nad = 0;
    loglen = 0; logbuf[0] = 0;

    ad = aml_scan(&nad);
    lg("ACPI: "); lgn((u32)nad, 10); lg(" namespace entries scanned\n");

    /* 1. controllers on PCI (Intel LPSS) */
    pci_scan();
    static const u8 classes[2][2] = { { 0x11, 0x80 }, { 0x0C, 0x80 } };
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 16 && ndw < MAX_DW; i++) {
            pci_dev_t d;
            if (!pci_find_class(classes[k][0], classes[k][1], 0x00, i, &d)) break;
            pci_to_d0(&d);
            u64 bar64 = pci_bar64(&d, 0);
            int placed = 0;
            u32 sz = 0, bar = 0, magic0 = 0;
            volatile u8 *base = NULL;
            /* A BAR the firmware left empty (Intel Serial IO in PCI mode) is placed by us;
             * several candidate addresses are tried, each checked by reading the controller's
             * identity register. A BAR the firmware did set is used as it is. */
            for (int attempt = 0; attempt < 5; attempt++) {
                if (!bar64 || attempt > 0) {
                    bar64 = pci_place_bar64(&d, 0, attempt, &sz);
                    placed = 1;
                    lg("PCI "); lgn((u32)d.dev, 16); lg("."); lgn((u32)d.fn, 16);
                    if (bar64) { lg(": BAR0 empty, tried "); lgx((u32)(bar64 >> 32)); lg(":"); lgx((u32)bar64);
                                 lg(" (size "); lgx(sz); lg(")\n"); }
                    else       { u32 ml, mh; u64 zs, ze, zl; pci_last_sizing(&ml, &mh, &zs, &ze, &zl);
                                 lg(": BAR0 empty, no (more) address to try; sizing "); lgx(mh); lg(":"); lgx(ml);
                                 lg(" size "); lgx((u32)zs); lg(" neighbours "); lgx((u32)(zl >> 32)); lg(":"); lgx((u32)zl);
                                 lg(" .. "); lgx((u32)(ze >> 32)); lg(":"); lgx((u32)ze); lg("\n"); }
                }
                bar = (u32)bar64;
                if (!bar64 || bar == 0xFFFFFFF0u) break;
                base = hmmio_map(bar64, 0x1000);                 /* also above 4 GB */
                if (!base) { lg("PCI "); lgn((u32)d.dev, 16); lg("."); lgn((u32)d.fn, 16);
                             lg(": registers above 4 GB, window failed\n"); break; }
                if (d.vendor == 0x8086) MMIO_W32(base + 0x204, 0x7);   /* LPSS: release resets */
                magic0 = MMIO_R32(base + DW_COMP_TYPE);
                lg("PCI "); lgn((u32)d.bus, 16); lg(":"); lgn((u32)d.dev, 16); lg("."); lgn((u32)d.fn, 16);
                lg(" "); lgx(((u32)d.vendor << 16) | d.device); lg(" bar "); lgx(bar);
                if (bar64 >> 32) { lg(" hi "); lgx((u32)(bar64 >> 32)); }
                lg(" id "); lgx(magic0); lg(magic0 == DW_COMP_MAGIC ? "\n" : " (not a DesignWare I2C)\n");
                if (magic0 == DW_COMP_MAGIC || !placed) break;
                hmmio_unmap(base); base = NULL;                  /* nothing there: next address */
            }
            if (!base || magic0 != DW_COMP_MAGIC) continue;
            dw_t *c = &dw[ndw];
            memset(c, 0, sizeof *c);
            c->base = base; c->pci = 1; c->bus = (u8)d.bus; c->dev = (u8)d.dev; c->fn = (u8)d.fn;
            strcpy(c->how, "pci");
            for (int a = 0; a < nad; a++)
                if (ad[a].has_adr && c->bus == 0 && path_is_pci_child(ad[a].path) &&
                    (ad[a].adr >> 16) == c->dev && (ad[a].adr & 0xFFFF) == c->fn) { dw_apply_acpi(c, &ad[a]); break; }
            if (!dw_setup(c)) continue;
            lg("controller: PCI "); lgn((u32)c->dev, 16); lg("."); lgn((u32)c->fn, 16);
            lg(" at "); lgx(bar); if (c->path[0]) { lg(" = "); lg(c->path); } lg("\n");
            ndw++;
        }
    }

    /* 2. controllers that exist only in ACPI (AMD; Intel Baytrail..Broadwell; hidden PCI) */
    for (int a = 0; a < nad && ndw < MAX_DW; a++) {
        const aml_dev_t *x = &ad[a];
        if (x->mem_base < 0x1000 || x->mem_len < 0x100 || x->mem_len > 0x100000) continue;
        int referenced = 0;
        for (int j = 0; j < nad; j++)
            if (ad[j].is_i2chid && ad[j].has_i2c && aml_path_eq(ad[j].i2c_src, x->path)) referenced = 1;
        if (!referenced && !known_dw_hid(x->hid) && !known_dw_hid(x->cid)) continue;
        int dup = 0;
        for (int i = 0; i < ndw; i++) if ((u32)dw[i].base == x->mem_base) { dup = 1; if (!dw[i].path[0]) dw_apply_acpi(&dw[i], x); }
        if (dup) continue;
        volatile u8 *base = (volatile u8 *)x->mem_base;
        u32 magic = MMIO_R32(base + DW_COMP_TYPE);
        if (magic != DW_COMP_MAGIC) {
            if (referenced) { lg("controller: "); lg(x->path); lg(" at "); lgx(x->mem_base); lg(": no DesignWare ID ("); lgx(magic); lg(")\n"); }
            continue;
        }
        dw_t *c = &dw[ndw];
        memset(c, 0, sizeof *c);
        c->base = base; strcpy(c->how, "acpi");
        dw_apply_acpi(c, x);
        if (!dw_setup(c)) continue;
        lg("controller: ACPI "); lg(x->path); lg(" ("); lg(x->hid); lg(") at "); lgx(x->mem_base); lg("\n");
        ndw++;
    }
    n_controllers = ndw;

    /* 3. the devices ACPI names */
    int tried = 0;
    for (int a = 0; a < nad && nhid < MAX_HID; a++) {
        const aml_dev_t *x = &ad[a];
        if (!x->is_i2chid || !x->has_i2c || x->i2c_addr > 0x7F) continue;
        tried++;
        lg("ACPI device "); lg(x->path); lg(" ["); lg(x->hid[0] ? x->hid : x->cid); lg("] addr "); lgx(x->i2c_addr);
        lg(" on "); lg(x->i2c_src); lg("\n");
        if (!x->i2c_addr) { lg("  address is filled in by the BIOS at run time: will probe the usual ones\n"); continue; }
        u16 regs[4]; int nr = 0;
        if (x->has_hid_reg) regs[nr++] = x->hid_reg;
        for (unsigned r = 0; r < 3; r++) if (!(x->has_hid_reg && x->hid_reg == probe_reg[r])) regs[nr++] = probe_reg[r];
        dw_t *c = dw_find_path(x->i2c_src);
        if (!c) { lg("  controller not found; trying every controller\n"); }
        for (int ci = 0; ci < ndw; ci++) {
            if (c && &dw[ci] != c) continue;
            if (x->i2c_speed && x->i2c_speed <= 100000 && !dw[ci].slow_bus) { dw[ci].slow_bus = 1; dw_setup(&dw[ci]); }
            if (probe_controller(&dw[ci], (u8)x->i2c_addr, regs, nr)) break;
            if (!c) continue;
            lg("  no answer from the device\n");
        }
    }

    /* 4. nothing from ACPI: the old way, the addresses touchpads usually have */
    if (!nhid && ndw) {
        lg("blind probe of "); lgn((u32)ndw, 10); lg(" controller(s)\n");
        for (int ci = 0; ci < ndw && nhid < MAX_HID; ci++)
            for (unsigned a = 0; a < sizeof probe_addr && nhid < MAX_HID; a++)
                if (probe_controller(&dw[ci], probe_addr[a], probe_reg, 3)) break;
    }

    status_text[0] = 0;
    if (!n_controllers) add_text(status_text, "no I2C controller found (PCI or ACPI)");
    else if (!nhid) {
        char t[16];
        itoa(n_controllers, t, 10);
        add_text(status_text, t);
        add_text(status_text, " I2C controllers, no pointing device found");
        if (tried) add_text(status_text, " (see: touchpad)");
    } else {
        add_text(status_text, "I2C-HID ");
        for (int i = 0; i < nhid; i++) {
            char t[16];
            if (i) add_text(status_text, " + ");
            add_text(status_text, hid[i].mode_ptp ? "touchpad(multi-touch) " :
                                  hid[i].have_rel ? "touchpad(mouse mode) " : "touchpad(absolute) ");
            utoa(hid[i].addr, t, 16); add_text(status_text, "@0x"); add_text(status_text, t);
        }
        mouse_ptr_attach(1);               /* the mouse layer now knows a built-in pointer exists */
        polling_on = 1;
    }
    serial_write("I2C-HID: "); serial_write(status_text); serial_write("\n");
    serial_write(logbuf);
}

/* Called from the timer tick (100 Hz): gesture timeouts every tick, the bus
 * poll at 50 Hz. A poll that keeps taking milliseconds (a bus slower than
 * assumed) would eat the machine, so a device whose polls are repeatedly
 * slow is switched off rather than allowed to. */
void i2chid_tick(void)
{
    static int busy, phase;
    if (!polling_on || busy) return;
    busy = 1;
    u32 now = timer_ms();
    for (int i = 0; i < nhid; i++)
        if (hid[i].have_abs && !hid[i].off) tp_poll(&hid[i].tp, now);
    if (++phase & 1) { busy = 0; return; }
    u32 khz = apic_tsc_khz();
    for (int i = 0; i < nhid; i++) {
        hid_t *h = &hid[i];
        if (h->off) continue;
        if (!h->ever && h->dead_polls > 2000) continue;  /* never spoke: stop bothering it */
        u8 buf[100];
        u32 t0 = 0, lo, hi;
        if (khz) { __asm__ volatile("rdtsc" : "=a"(t0), "=d"(hi)); }
        if (dw_xfer(h->c, h->addr, 0, 0, buf, h->in_size) == 0) deliver(h, buf, h->in_size);
        else { if (h->dead_polls < 100000) h->dead_polls++; h->n_err++; }
        if (khz) {
            __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
            u32 us = (lo - t0) / (khz / 1000 ? khz / 1000 : 1);
            if (us > 3000) { if (++h->slow >= 3) { h->off = 1; serial_write("I2C-HID: polling too slow, switched off\n"); } }
            else h->slow = 0;
        }
        /* multi-touch mode that never produces a usable frame: go back to the pad's own mouse mode */
        if (h->mode_ptp && h->n_reports >= 150 && h->n_frames == 0 && h->n_mouse == 0) {
            if (hid_set_mode(h, 0) > 0) { h->mode_ptp = 0; serial_write("I2C-HID: multi-touch gave nothing, back to mouse mode\n"); }
            h->n_reports = 0;
        }
    }
    busy = 0;
}

static void lcat(char *dst, size_t cap, const char *s)
{
    size_t n = strlen(dst);
    while (*s && n + 1 < cap) dst[n++] = *s++;
    dst[n] = 0;
}

/* ---- the `touchpad` shell command ------------------------------------------- */
void i2chid_report(void (*out)(const char *line))
{
    char line[96];
    int n = 0;
    out(status_text);
    for (int i = 0; i < loglen; i++) {
        if (logbuf[i] == '\n' || n >= (int)sizeof line - 1) { line[n] = 0; out(line); n = 0; if (logbuf[i] != '\n') line[n++] = logbuf[i]; }
        else line[n++] = logbuf[i];
    }
    if (n) { line[n] = 0; out(line); }
    for (int i = 0; i < nhid; i++) {
        hid_t *h = &hid[i];
        char t[16];
        line[0] = 0;
        lcat(line, sizeof line, "dev "); utoa((u32)i, t, 10); lcat(line, sizeof line, t);
        lcat(line, sizeof line, h->off ? " OFF" : (h->mode_ptp ? " multi-touch" : (h->have_rel ? " mouse-mode" : " absolute")));
        lcat(line, sizeof line, " reports "); utoa(h->n_reports, t, 10); lcat(line, sizeof line, t);
        lcat(line, sizeof line, " frames "); utoa(h->n_frames, t, 10); lcat(line, sizeof line, t);
        lcat(line, sizeof line, " mouse "); utoa(h->n_mouse, t, 10); lcat(line, sizeof line, t);
        lcat(line, sizeof line, " errors "); utoa(h->n_err, t, 10); lcat(line, sizeof line, t);
        out(line);
    }
}

int i2chid_command(const char *what)
{
    int hit = 0;
    for (int i = 0; i < nhid; i++) {
        hid_t *h = &hid[i];
        if (!strcmp(what, "mouse"))   { if (h->have_abs && hid_set_mode(h, 0) > 0) { h->mode_ptp = 0; hit = 1; } }
        else if (!strcmp(what, "ptp")) { if (h->have_abs && hid_set_mode(h, 1) > 0) { h->mode_ptp = 1; h->n_reports = 0; hit = 1; } }
        else if (!strcmp(what, "natural")) { h->tp.natural = 1; hit = 1; }
        else if (!strcmp(what, "classic")) { h->tp.natural = 0; hit = 1; }
        else if (!strcmp(what, "tap on"))  { h->tp.tap_enabled = 1; hit = 1; }
        else if (!strcmp(what, "tap off")) { h->tp.tap_enabled = 0; hit = 1; }
    }
    return hit;
}
