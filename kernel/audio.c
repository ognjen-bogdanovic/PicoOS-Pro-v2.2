/* audio.c -- real 16-bit PCM output through an AC'97 PCI controller.
 *
 * The NABM engine reads a 32-entry buffer descriptor ring.  PicoOS polls
 * CIV instead of requiring another IRQ handler; the Browser already offers
 * PCM regularly, and every offer first retires completed DMA buffers.
 * Samples are linearly resampled to the codec's always-available 48 kHz
 * stereo format.  No device, no success: pcm_open() fails closed.
 */
#include "pico.h"
#include "audio.h"

#define AC97_BUFS       32
#define AC97_FRAMES     2048
#define PO_BDBAR        0x10
#define PO_CIV          0x14
#define PO_LVI          0x15
#define PO_SR           0x16
#define PO_CR           0x1b
#define CR_RUN          0x01
#define CR_RESET        0x02

typedef struct { u32 address; u16 samples; u16 control; } ac97_bd_t;

static struct {
    int present, active, running, paused;
    int volume;
    u16 nam, nabm;
    ac97_bd_t *bd;
    i16 *pcm;
    int head, partial, queued, last_civ;
    int channels;
    u32 step;
    /* Validation counters are also useful when diagnosing real hardware. */
    u32 calls, input_frames, output_frames, queued_total, retired_total, zero_returns;
    u32 early_zero, full_zero, last_frames, last_ms, last_queued, last_after_retire;
    u32 first_queue_ms, last_queue_ms, last_retire_ms, last_status, dch_restarts;
    u64 phase;
} au;

static void retire(void)
{
    if (!au.running) return;
    au.last_status = inw((u16)(au.nabm + PO_SR));
    int civ = inb((u16)(au.nabm + PO_CIV)) & (AC97_BUFS - 1);
    int done = (civ - au.last_civ) & (AC97_BUFS - 1);
    if (done > au.queued) done = au.queued; /* halted/reset hardware */
    au.queued -= done;
    au.retired_total += (u32)done;
    if (done) au.last_retire_ms = timer_ms();
    au.last_civ = civ;
}

static void queue_buffer(void)
{
    int filled = au.head;
    int halted = au.running && (inw((u16)(au.nabm + PO_SR)) & 1);
    outb((u16)(au.nabm + PO_LVI), (u8)filled);
    au.head = (au.head + 1) & (AC97_BUFS - 1);
    au.queued++;
    au.queued_total++;
    au.partial = 0;
    if (!au.first_queue_ms) au.first_queue_ms = timer_ms();
    au.last_queue_ms = timer_ms();
    if (!au.running && !au.paused) {
        outl((u16)(au.nabm + PO_BDBAR), (u32)au.bd);
        outw((u16)(au.nabm + PO_SR), 0x001f);
        au.last_civ = inb((u16)(au.nabm + PO_CIV)) & (AC97_BUFS - 1);
        outb((u16)(au.nabm + PO_CR), CR_RUN);
        au.running = 1;
    } else if (halted && !au.paused) {
        /* DCH means the engine consumed LVI before more data was offered.
         * Merely changing LVI is not portable: explicitly clear the status
         * and restart now that a successor exists. At true EOS no new buffer
         * is queued, so the final completed buffer is never replayed. */
        au.last_civ = inb((u16)(au.nabm + PO_CIV)) & (AC97_BUFS - 1);
        outw((u16)(au.nabm + PO_SR), 0x001f);
        outb((u16)(au.nabm + PO_CR), 0);
        outb((u16)(au.nabm + PO_CR), CR_RUN);
        au.dch_restarts++;
    }
}

static i16 interpolate(i16 a, i16 b, u32 fraction)
{
    i32 wa = (i32)(65536u - fraction), wb = (i32)fraction;
    return (i16)(((i32)a * wa + (i32)b * wb) >> 16);
}
static i16 ac97_scale(i16 sample)
{
    i32 g = (i32)au.volume * (i32)au.volume;        /* perceptual curve */
    return (i16)((i32)sample * g / 10000 * 7 / 10);
}

static pci_dev_t ac97_dev;
static int ac97_init(void)
{
    pci_dev_t d;
    if (au.present || !pci_find_class(0x04, 0x01, 0xff, 0, &d)) return au.present;
    if (!pci_bar_is_io(&d, 0) || !pci_bar_is_io(&d, 1)) return 0;
    au.nam = (u16)pci_bar(&d, 0);
    au.nabm = (u16)pci_bar(&d, 1);
    if (!au.nam || !au.nabm) return 0;
    pci_enable_bus_master(&d);

    outb((u16)(au.nabm + PO_CR), CR_RESET);
    for (int i = 0; i < 100 && (inb((u16)(au.nabm + PO_CR)) & CR_RESET); i++) sleep_ms(1);
    outw(au.nam, 0);                       /* cold codec reset */
    sleep_ms(20);
    if (inw((u16)(au.nam + 0x18)) == 0xffff) return 0;
    outw((u16)(au.nam + 0x26), 0x0000);    /* power up every codec block */
    outw((u16)(au.nam + 0x02), 0x0000);    /* master: unmuted, 0 dB */
    outw((u16)(au.nam + 0x04), 0x0000);    /* headphone/aux out when present */
    outw((u16)(au.nam + 0x18), 0x0000);    /* PCM out: unmuted, 0 dB */
    outw((u16)(au.nam + 0x2a), 0x0000);    /* fixed 48 kHz, no VRA required */

    au.bd = kmalloc(AC97_BUFS * sizeof(*au.bd));
    au.pcm = kmalloc(AC97_BUFS * AC97_FRAMES * 2 * sizeof(i16));
    if (!au.bd || !au.pcm) return 0;
    mem_disown(au.bd); mem_disown(au.pcm);
    memset(au.pcm, 0, AC97_BUFS * AC97_FRAMES * 2 * sizeof(i16));
    for (int i = 0; i < AC97_BUFS; i++) {
        au.bd[i].address = (u32)(au.pcm + i * AC97_FRAMES * 2);
        au.bd[i].samples = AC97_FRAMES * 2;
        au.bd[i].control = 0;
    }
    au.present = 1;
    ac97_dev = d;
    return 1;
}

static int ac97_open(int rate, int channels)
{
    if (!au.present || au.active || rate < 8000 || rate > 96000 || (channels != 1 && channels != 2)) return -1;
    outb((u16)(au.nabm + PO_CR), CR_RESET);
    for (int i = 0; i < 100 && (inb((u16)(au.nabm + PO_CR)) & CR_RESET); i++) sleep_ms(1);
    memset(au.pcm, 0, AC97_BUFS * AC97_FRAMES * 2 * sizeof(i16));
    au.active = 1; au.running = 0; au.paused = 0;
    au.head = au.partial = au.queued = au.last_civ = 0;
    au.calls = au.input_frames = au.output_frames = au.queued_total = au.retired_total = au.zero_returns = 0;
    au.early_zero = au.full_zero = au.last_frames = au.last_ms = au.last_queued = au.last_after_retire = 0;
    au.first_queue_ms = au.last_queue_ms = au.last_retire_ms = au.last_status = au.dch_restarts = 0;
    au.channels = channels; au.phase = 0;
    au.step = (u32)(rate / 48000) * 65536u + (u32)(rate % 48000) * 65536u / 48000u;
    return au.step ? 0 : -1;
}

static int ac97_write(const i16 *input, int frames)
{
    if (!au.active || frames < 0 || (frames && !input)) return -1;
    au.calls++; au.last_frames = (u32)frames; au.last_ms = timer_ms(); au.last_queued = (u32)au.queued;
    if (au.paused) { au.zero_returns++; au.early_zero++; return 0; }
    if (!frames) {
        if (!input && au.partial) {
            i16 *tail = au.pcm + (au.head * AC97_FRAMES + au.partial) * 2;
            memset(tail, 0, (size_t)(AC97_FRAMES - au.partial) * 2 * sizeof(i16));
            queue_buffer();
        }
        au.zero_returns++; au.early_zero++; return 0;
    }
    retire();
    au.last_after_retire = (u32)au.queued;
    if (au.queued >= AC97_BUFS) au.full_zero++;
    u32 generated = 0;
    while (au.queued < AC97_BUFS) {
        u32 index = (u32)(au.phase >> 16);
        if (index + 1 >= (u32)frames) break; /* retain the boundary frame for interpolation */
        u32 fraction = (u32)au.phase & 0xffff;
        i16 *out = au.pcm + (au.head * AC97_FRAMES + au.partial) * 2;
        if (au.channels == 2) {
            out[0] = ac97_scale(interpolate(input[index * 2], input[index * 2 + 2], fraction));
            out[1] = ac97_scale(interpolate(input[index * 2 + 1], input[index * 2 + 3], fraction));
        } else {
            i16 sample = ac97_scale(interpolate(input[index], input[index + 1], fraction));
            out[0] = out[1] = sample;
        }
        au.phase += au.step;
        generated++;
        if (++au.partial == AC97_FRAMES) queue_buffer();
    }
    u32 used = (u32)(au.phase >> 16);
    if (used > (u32)frames) used = (u32)frames;
    au.phase -= (u64)used << 16;
    au.input_frames += used; au.output_frames += generated;
    if (!used) au.zero_returns++;
    return (int)used;
}

static int ac97_buffered_ms(void)
{
    if (!au.active) return 0;
    retire();
    return (int)((u32)au.queued * AC97_FRAMES * 1000u / 48000u);
}

static void ac97_pause(int paused)
{
    if (!au.active) return;
    paused = !!paused;
    if (au.paused == paused) return;
    au.paused = paused;
    if (au.running) outb((u16)(au.nabm + PO_CR), paused ? 0 : CR_RUN);
}

static void ac97_close(void)
{
    if (!au.active) return;
    outb((u16)(au.nabm + PO_CR), CR_RESET);
    au.active = au.running = au.paused = 0;
    au.queued = au.partial = 0;
}

/* ---- device-independent selection and append-only API support -------- */
#define PCM_MAX_OUTPUTS 24
typedef struct { int driver, sub; char name[64]; } pcm_output_t;
static pcm_output_t outputs[PCM_MAX_OUTPUTS];
static int output_count, output_selected = -1, output_active = -1;
static int master_volume = 100, master_muted;
static int audio_scanned;

static void output_add(int driver, int sub, const char *name)
{
    if (output_count >= PCM_MAX_OUTPUTS) return;
    outputs[output_count].driver = driver;
    outputs[output_count].sub = sub;
    strncpy(outputs[output_count].name, name, sizeof outputs[output_count].name - 1);
    outputs[output_count].name[sizeof outputs[output_count].name - 1] = 0;
    output_count++;
}

static void apply_master_volume(void)
{
    int effective = master_muted ? 0 : master_volume;
    au.volume = effective;
    hda_set_volume(effective);
}

/* driver == 2: an output from a downloaded driver (kernel/drv.c) */
#include "../include/kdrv.h"
#define PCM_MAX_MODS 4
static struct { const kdrv_pcm_ops_t *ops; void *ctx; } mods[PCM_MAX_MODS];
static int nmods;
int ac97_present(u8 b, u8 d, u8 f) { return au.present && ac97_dev.bus == b && ac97_dev.dev == d && ac97_dev.fn == f; }
int pcm_gain_now(void) { return master_muted ? 0 : master_volume; }
int pcm_add_module(const kdrv_pcm_ops_t *ops, void *ctx, const char *name)
{
    if (!ops || nmods >= PCM_MAX_MODS || output_count >= PCM_MAX_OUTPUTS) return -1;
    mods[nmods].ops = ops; mods[nmods].ctx = ctx;
    output_add(2, nmods, name);
    nmods++;
    if (output_selected < 0) output_selected = output_count - 1;
    return output_count - 1;
}
#define MOD(o) (&mods[(o)->sub])

int pcm_init(void)
{
    if (audio_scanned) return output_count;
    audio_scanned = 1;
    output_count = 0; output_selected = output_active = -1;
    if (ac97_init()) output_add(0, 0, "AC'97 48 kHz stereo PCM");
    int hda_count = hda_init();
    for (int i = 0; i < hda_count; i++) {
        hda_refresh_output(i);  /* read pin-sense/ELD before this becomes a candidate */
        output_add(1, i, hda_output_name(i));
    }
    /* Auto-pick a real, confirmed-connected output instead of always taking
     * outputs[0]: that used to just as easily be an unplugged DisplayPort
     * or HDMI pin, which looks identical to "no sound" from the desktop.
     * AC'97 and an HDA pin with valid ELD both count; a digital pin with no
     * ELD yet is skipped for the default and stays manually selectable. */
    if (output_count) {
        output_selected = 0;
        for (int i = 0; i < output_count; i++) {
            if (outputs[i].driver == 0 || hda_output_connected(outputs[i].sub)) {
                output_selected = i;
                break;
            }
        }
    }
    apply_master_volume();
    return output_count;
}

const char *pcm_name(void)
{
    return output_selected >= 0 ? outputs[output_selected].name : "no supported PCM device";
}
int pcm_output_count(void) { return output_count; }
int pcm_output_name(int index, char *out, int max)
{
    if (!out || max <= 0) return 0;
    out[0] = 0;
    if (index < 0 || index >= output_count) return 0;
    strncpy(out, outputs[index].name, (u32)max - 1);
    out[max - 1] = 0;
    return 1;
}
int pcm_select(int index)
{
    if (index < 0) return output_selected;
    if (index >= output_count || output_active >= 0) return -1;
    pcm_output_t *o = &outputs[index];
    if (o->driver == 1) {
        hda_refresh_output(o->sub);
        strncpy(o->name, hda_output_name(o->sub), sizeof o->name - 1);
        o->name[sizeof o->name - 1] = 0;
    }
    output_selected = index;
    return 0;
}
int pcm_volume(int percent)
{
    if (percent >= 0) {
        if (percent > 100) percent = 100;
        master_volume = percent;
        apply_master_volume();
    }
    return master_volume;
}
int pcm_mute(int muted)
{
    if (muted >= 0) {
        master_muted = !!muted;
        apply_master_volume();
    }
    return master_muted;
}

/* who holds the output, so that a program which closes, crashes or starts a
 * second video does not leave it busy until the next restart */
static int pcm_owner;
void pcm_close(void);

void pcm_release_task(int pid)
{
    if (output_active >= 0 && pcm_owner == pid) pcm_close();
}

int pcm_open(int rate, int channels)
{
    if (output_active >= 0 && pcm_owner == task_self()) pcm_close();
    if (output_selected < 0 || output_active >= 0 || rate < 8000 || rate > 96000 ||
        (channels != 1 && channels != 2)) return -1;
    pcm_output_t *o = &outputs[output_selected];
    int r = o->driver == 0 ? ac97_open(rate, channels)
          : o->driver == 2 ? MOD(o)->ops->open(MOD(o)->ctx, rate, channels)
                           : hda_open(o->sub, rate, channels);
    if (r == 0) {
        output_active = output_selected;
        pcm_owner = task_self();
        if (o->driver == 1) {
            strncpy(o->name, hda_output_name(o->sub), sizeof o->name - 1);
            o->name[sizeof o->name - 1] = 0;
        }
    }
    apply_master_volume();
    return r;
}
int pcm_write(const i16 *input, int frames)
{
    if (output_active < 0) return -1;
    pcm_output_t *o = &outputs[output_active];
    return o->driver == 0 ? ac97_write(input, frames)
         : o->driver == 2 ? MOD(o)->ops->write(MOD(o)->ctx, (const short *)input, frames)
                          : hda_write(o->sub, input, frames);
}
int pcm_buffered_ms(void)
{
    if (output_active < 0) return 0;
    pcm_output_t *o = &outputs[output_active];
    return o->driver == 0 ? ac97_buffered_ms() : o->driver == 2 ? MOD(o)->ops->buffered_ms(MOD(o)->ctx) : hda_buffered_ms(o->sub);
}
void pcm_pause(int paused)
{
    if (output_active < 0) return;
    pcm_output_t *o = &outputs[output_active];
    if (o->driver == 0) ac97_pause(paused); else if (o->driver == 2) MOD(o)->ops->pause(MOD(o)->ctx, paused); else hda_pause(o->sub, paused);
}
void pcm_close(void)
{
    if (output_active < 0) return;
    pcm_output_t *o = &outputs[output_active];
    if (o->driver == 0) ac97_close(); else if (o->driver == 2) MOD(o)->ops->close(MOD(o)->ctx); else hda_close(o->sub);
    output_active = -1;
}
