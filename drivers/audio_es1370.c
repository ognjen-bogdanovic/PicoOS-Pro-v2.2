/* audio_es1370.c -- Ensoniq AudioPCI ES1370 (Creative Sound Blaster PCI64 /
 * PCI128 and QEMU's "-device ES1370"), written for PicoOS from the ES1370
 * register description.  Plays through DAC2 at 44.1 kHz, 16-bit stereo.
 *
 * DAC2 loops over one DMA ring forever.  The driver never takes an IRQ: it
 * reads the chip's play position whenever a program writes sound or asks
 * how much is queued, zeroes what has been played (so a program that stops
 * writing hears silence, not a loop), and writes new sound ahead of it.
 */
#include "drv.h"

#define CONTROL   0x00
#define STATUS    0x04
#define MEMPAGE   0x0C
#define CODEC     0x10
#define SCTRL     0x20
#define DAC2_CNT  0x28
#define DAC2_FRM  0x38               /* page 0x0C */
#define DAC2_SIZE 0x3C               /* page 0x0C: low = longwords - 1, high = position */

#define C_DAC2_EN (1u << 5)
#define C_CDC_EN  (1u << 1)
#define S_CSTAT   (1u << 10)
#define RATE      44100
#define RING      16384              /* frames: 64 KB, 0.37 s */

static struct {
    u16 io;
    i16 *ring;
    int open, running, paused, ch;
    u32 step, phase;                 /* input frames per output frame, Q16 */
    u32 wpos, seen;                  /* frames */
    int queued;
} E;

static void codec(u8 reg, u8 val)
{
    for (int i = 0; i < 100 && (inl(E.io + STATUS) & S_CSTAT); i++) K->udelay(10);
    outw(E.io + CODEC, (u16)(reg << 8 | val));
    K->udelay(20);
}

static u32 hw_pos(void)
{
    outl(E.io + MEMPAGE, 0x0C);
    return (inl(E.io + DAC2_SIZE) >> 16) % RING;
}

/* account for what the chip has played since the last look */
static void advance(void)
{
    if (!E.running) return;
    u32 r = hw_pos();
    u32 done = (r + RING - E.seen) % RING;
    for (u32 i = 0, p = E.seen; i < done; i++, p = (p + 1) % RING) { E.ring[p * 2] = 0; E.ring[p * 2 + 1] = 0; }
    E.seen = r;
    E.queued -= (int)done;
    if (E.queued < 0) { E.queued = 0; E.wpos = (r + 64) % RING; }   /* ran dry: restart just ahead */
}

static int es_open(void *ctx, int rate, int ch)
{
    (void)ctx;
    if (E.open || rate < 8000 || rate > 96000 || (ch != 1 && ch != 2)) return -1;
    memset(E.ring, 0, RING * 4);
    E.ch = ch; E.phase = 0;
    E.step = (u32)rate / RATE * 65536u + (u32)rate % RATE * 65536u / RATE;
    E.wpos = 64; E.seen = 0; E.queued = 0;
    E.open = 1; E.paused = 0; E.running = 0;
    return 0;
}

static void start(void)
{
    u32 c = inl(E.io + CONTROL) & ~C_DAC2_EN;
    outl(E.io + CONTROL, c);
    outl(E.io + MEMPAGE, 0x0C);
    outl(E.io + DAC2_FRM, (u32)E.ring);
    outl(E.io + DAC2_SIZE, RING - 1);
    outl(E.io + DAC2_CNT, 1023);
    outl(E.io + SCTRL, (3u << 2) | (2u << 19));        /* 16-bit stereo, no IRQ */
    outl(E.io + CONTROL, c | C_DAC2_EN);
    E.running = 1; E.seen = 0;
}

static inline i16 lerp(i16 a, i16 b, u32 f) { return (i16)(a + (((int)b - a) * (int)f >> 16)); }

static int es_write(void *ctx, const short *in, int frames)
{
    (void)ctx;
    if (!E.open || frames < 0) return -1;
    if (E.paused || !frames || !in) return 0;
    advance();
    int gain = K->pcm_gain();
    int room = RING - 256 - E.queued;
    u32 made = 0;
    while (room-- > 0) {
        u32 idx = E.phase >> 16;
        if (idx + 1 >= (u32)frames) break;
        u32 f = E.phase & 0xFFFF;
        int l, r;
        if (E.ch == 2) { l = lerp(in[idx * 2], in[idx * 2 + 2], f); r = lerp(in[idx * 2 + 1], in[idx * 2 + 3], f); }
        else l = r = lerp(in[idx], in[idx + 1], f);
        E.ring[E.wpos * 2] = (i16)(l * gain / 100);
        E.ring[E.wpos * 2 + 1] = (i16)(r * gain / 100);
        E.wpos = (E.wpos + 1) % RING;
        E.phase += E.step;
        made++;
    }
    E.queued += (int)made;
    u32 used = E.phase >> 16;
    if (used > (u32)frames) used = (u32)frames;
    E.phase -= used << 16;
    if (!E.running && E.queued > 2048) start();
    return (int)used;
}

static int es_buffered(void *ctx) { (void)ctx; if (!E.open) return 0; advance(); return E.queued * 1000 / RATE; }

static void es_pause(void *ctx, int p)
{
    (void)ctx;
    if (!E.open || E.paused == !!p) return;
    E.paused = !!p;
    if (!E.running) return;
    u32 c = inl(E.io + CONTROL);
    outl(E.io + CONTROL, p ? (c & ~C_DAC2_EN) : (c | C_DAC2_EN));
}

static void es_close(void *ctx)
{
    (void)ctx;
    outl(E.io + CONTROL, inl(E.io + CONTROL) & ~C_DAC2_EN);
    E.open = E.running = 0;
}

static const kdrv_pcm_ops_t ops = { es_open, es_write, es_buffered, es_pause, es_close };
static const u32 ids[] = { 0x12745000, 0 };

int drv_main(char *st, int max)
{
    kdrv_pci_t p;
    if (!d_find(ids, 0, &p)) { d_cat(st, max, "no ES1370 sound card"); return 0; }
    if (K->pci_claim(&p) < 0) { d_cat(st, max, "card already has a driver"); return 0; }
    E.io = (u16)K->pci_bar(&p, 0);
    K->pci_wr(&p, 4, K->pci_rd(&p, 4) | 0x5);
    K->pci_master(&p);
    E.ring = K->dma_alloc(RING * 4, 4096);
    if (!E.ring) { d_cat(st, max, "out of memory"); return -1; }
    /* clock divider for 44.1 kHz on DAC2: 1411200 / rate - 2 */
    outl(E.io + CONTROL, ((1411200u / RATE - 2) << 16) | C_CDC_EN);
    outl(E.io + SCTRL, 0);
    /* AK4531 codec: out of reset, master and voice (DAC2) up, voice into the mixer */
    codec(0x16, 0x03);
    codec(0x17, 0x00);
    codec(0x00, 0x00); codec(0x01, 0x00);      /* master 0 dB */
    codec(0x02, 0x06); codec(0x03, 0x06);      /* voice 0 dB */
    codec(0x10, 0x00); codec(0x11, 0x0C);      /* mixer: voice left/right */
    if (K->pcm_register(&ops, 0, "Ensoniq ES1370 44.1 kHz stereo") < 0) { d_cat(st, max, "sound outputs full"); return -1; }
    d_cat(st, max, "ES1370 sound, 44.1 kHz stereo, i/o ");
    d_hex(st, max, E.io, 4);
    return 1;
}
