/* hda.c -- polled Intel High Definition Audio PCM output.
 *
 * This is a real HDA controller/codec driver, not PCI detection alone:
 * CORB/RIRB verbs discover audio function groups and DAC -> pin paths, and a
 * 32-entry Buffer Descriptor List streams 48 kHz signed 16-bit stereo PCM.
 * Analogue, HDMI, DisplayPort and other digital routes are named separately.
 * Codec-dependent monitor behaviour is not claimed without physical testing.
 */
#include "pico.h"
#include "audio.h"
#include "hda_digital.h"

#define HDA_MAX_CONTROLLERS 4
#define HDA_MAX_OUTPUTS 20
#define HDA_MAX_WIDGETS 128
#define HDA_MAX_PATH 7
#define HDA_BUFS 32
#define HDA_FRAMES 2048
#define HDA_BUF_BYTES (HDA_FRAMES * 2 * 2)
#define HDA_RING_BYTES (HDA_BUFS * HDA_BUF_BYTES)
#define HDA_FMT_48K_16_STEREO 0x0011u

#define R_GCAP 0x00
#define R_GCTL 0x08
#define R_STATESTS 0x0e
#define R_INTCTL 0x20
#define R_CORBLBASE 0x40
#define R_CORBUBASE 0x44
#define R_CORBWP 0x48
#define R_CORBRP 0x4a
#define R_CORBCTL 0x4c
#define R_CORBSIZE 0x4e
#define R_RIRBLBASE 0x50
#define R_RIRBUBASE 0x54
#define R_RIRBWP 0x58
#define R_RIRBINTCNT 0x5a
#define R_RIRBCTL 0x5c
#define R_RIRBSTS 0x5d
#define R_RIRBSIZE 0x5e
#define R_SD_BASE 0x80
#define SD_CTL 0x00
#define SD_STS 0x03
#define SD_LPIB 0x04
#define SD_CBL 0x08
#define SD_LVI 0x0c
#define SD_FMT 0x12
#define SD_BDPL 0x18
#define SD_BDPU 0x1c

#define V_GET_PARAM 0xf00
#define V_GET_CONN 0xf02
#define V_GET_CONFIG 0xf1c
#define V_GET_PIN_SENSE 0xf09
#define V_GET_DIP_SIZE 0xf2e
#define V_GET_ELDD 0xf2f
#define V_GET_DIP_XMIT 0xf32
#define V_SET_POWER 0x705
#define V_SET_STREAM 0x706
#define V_SET_PIN 0x707
#define V_SET_EAPD 0x70c
#define V_SET_SELECT 0x701
#define V_SET_AMP 0x003
#define V_SET_FORMAT 0x002
#define V_SET_DIGITAL1 0x70d
#define V_SET_DIGITAL2 0x70e
#define V_SET_CHAN_COUNT 0x72d
#define V_SET_DIP_INDEX 0x730
#define V_SET_DIP_DATA 0x731
#define V_SET_DIP_XMIT 0x732
#define V_SET_CHAN_SLOT 0x734

typedef struct { u32 address, high, length, control; } hda_bdl_t;

typedef struct {
    u16 nid;
    u8 type, nconn;
    u32 caps, pincaps, config;
    u16 conn[32];
} hda_widget_t;

typedef struct {
    int controller, codec, afg, dac, pin;
    int digital, displayport, device_kind;
    int eld_valid, eld_connection;
    int connection_override;      /* no-ELD dual-mode graphical HDMI/DP choice */
    int path_len;
    u16 path[HDA_MAX_PATH];       /* pin back towards, but excluding, DAC */
    u8 connection[HDA_MAX_PATH];  /* each node's input towards that DAC */
    u8 path_type[HDA_MAX_PATH];
    u8 path_nconn[HDA_MAX_PATH];
    u32 pin_caps, codec_vendor;
    char monitor[HDA_ELD_MAX_NAME + 1];
    char name[64];
} hda_output_t;

typedef struct {
    pci_dev_t pci;
    volatile u8 *mmio;
    int present, sd, stream_tag, corb_entries;
    u32 *corb;
    u32 *rirb;                    /* two dwords per response */
    int corb_wp, rirb_rp;
    hda_bdl_t *bdl;
    i16 *pcm;
    int active, output, running, paused;
    int head, tail, partial, queued, last_pos, channels;
    u32 step;
    u64 phase;
} hda_controller_t;

static hda_controller_t controllers[HDA_MAX_CONTROLLERS];
static hda_output_t hda_outputs[HDA_MAX_OUTPUTS];
static int hda_controller_count, hda_output_count, hda_volume = 100;

#ifdef HDA_TRACE
static void hda_debug(const char *label, u32 value)
{
    static const char hex[] = "0123456789abcdef";
    char b[9]; int i = 0;
    if (!value) b[i++] = '0';
    while (value && i < 8) { b[i++] = hex[value & 15]; value >>= 4; }
    b[i] = 0;
    serial_write("HDA "); serial_write(label); serial_write("=0x");
    while (i) { char one[2]; one[0] = b[--i]; one[1] = 0; serial_write(one); }
    serial_write("\n");
}
#define HDA_DBG hda_debug
#else
#define HDA_DBG(label, value) do { } while (0)
#endif
static hda_widget_t *widgets;      /* HDA_MAX_WIDGETS, from the heap (keeps the low kernel small) */
static int widget_count;
static u8 visited[HDA_MAX_WIDGETS];
static u16 reverse_path[HDA_MAX_PATH];
static u8 reverse_connection[HDA_MAX_PATH];
static int reverse_len;

static u8 rd8(hda_controller_t *c, u32 off) { return *(volatile u8 *)(c->mmio + off); }
static u16 rd16(hda_controller_t *c, u32 off) { return *(volatile u16 *)(c->mmio + off); }
static u32 rd32(hda_controller_t *c, u32 off) { return *(volatile u32 *)(c->mmio + off); }
static void wr8(hda_controller_t *c, u32 off, u8 v) { *(volatile u8 *)(c->mmio + off) = v; }
static void wr16(hda_controller_t *c, u32 off, u16 v) { *(volatile u16 *)(c->mmio + off) = v; }
static void wr32(hda_controller_t *c, u32 off, u32 v) { *(volatile u32 *)(c->mmio + off) = v; }

static void *hda_dma(u32 size, u32 align)
{
    u8 *raw = (u8 *)kmalloc(size + align + 8);
    if (!raw) return NULL;
    mem_disown(raw);
    u32 a = ((u32)raw + 4 + align - 1) & ~(align - 1);
    ((u32 *)a)[-1] = (u32)raw;
    memset((void *)a, 0, size);
    return (void *)a;
}

static int hda_wait_bits16(hda_controller_t *c, u32 off, u16 mask, u16 value, int ms)
{
    for (int i = 0; i < ms; i++) {
        if ((rd16(c, off) & mask) == value) return 0;
        sleep_ms(1);
    }
    return -1;
}

static int hda_reset(hda_controller_t *c)
{
    u32 g = rd32(c, R_GCTL);
    wr32(c, R_GCTL, g & ~1u);
    for (int i = 0; i < 100 && (rd32(c, R_GCTL) & 1); i++) sleep_ms(1);
    if (rd32(c, R_GCTL) & 1) return -1;
    sleep_ms(2);
    wr32(c, R_GCTL, rd32(c, R_GCTL) | 1u);
    for (int i = 0; i < 100 && !(rd32(c, R_GCTL) & 1); i++) sleep_ms(1);
    if (!(rd32(c, R_GCTL) & 1)) return -1;
    sleep_ms(100);                       /* codec STATESTS settles after reset */
    return 0;
}

static int hda_rings(hda_controller_t *c)
{
    c->corb = (u32 *)hda_dma(256 * 4, 128);
    c->rirb = (u32 *)hda_dma(256 * 8, 128);
    if (!c->corb || !c->rirb) return -1;
    wr8(c, R_CORBCTL, 0); wr8(c, R_RIRBCTL, 0);
    wr32(c, R_CORBLBASE, (u32)c->corb); wr32(c, R_CORBUBASE, 0);
    wr32(c, R_RIRBLBASE, (u32)c->rirb); wr32(c, R_RIRBUBASE, 0);
    int size = -1;
    for (int candidate = 2; candidate >= 0; candidate--) {
        wr8(c, R_CORBSIZE, (u8)candidate);
        wr8(c, R_RIRBSIZE, (u8)candidate);
        if ((rd8(c, R_CORBSIZE) & 3) == candidate &&
            (rd8(c, R_RIRBSIZE) & 3) == candidate) { size = candidate; break; }
    }
    if (size < 0) return -1;
    c->corb_entries = size == 2 ? 256 : size == 1 ? 16 : 2;
    wr16(c, R_CORBRP, 0x8000);
    if (hda_wait_bits16(c, R_CORBRP, 0x8000, 0x8000, 100) < 0) return -1;
    wr16(c, R_CORBRP, 0);
    if (hda_wait_bits16(c, R_CORBRP, 0x8000, 0, 100) < 0) return -1;
    wr16(c, R_CORBWP, 0);
    c->corb_wp = 0; c->rirb_rp = 0;
    wr16(c, R_RIRBINTCNT, 1);
    wr8(c, R_RIRBSTS, 1);
    wr32(c, R_INTCTL, 0);                 /* polled commands and PCM */
    wr8(c, R_RIRBCTL, 3); wr8(c, R_CORBCTL, 2);
    return 0;
}

static u32 hda_verb(hda_controller_t *c, int codec, int nid, u32 verb, u32 payload)
{
    u32 command = ((u32)codec << 28) | ((u32)nid << 20);
    command |= verb <= 0xf ? (verb << 16) | (payload & 0xffffu)
                           : (verb << 8) | (payload & 0xffu);
    int mask = c->corb_entries - 1;
    int caught_up = 0;
    for (int wait = 0; wait < 100; wait++) {
        if ((rd16(c, R_CORBRP) & mask) == c->corb_wp) { caught_up = 1; break; }
        sleep_ms(1);
    }
    if (!caught_up) { HDA_DBG("corb_stuck", (u32)c->corb_wp); return 0; }
    int next = (c->corb_wp + 1) & mask;
    c->corb[next] = command;
    __sync_synchronize();
    c->corb_wp = next;
    wr16(c, R_CORBWP, (u16)next);
    for (int wait = 0; wait < 200; wait++) {
        int wp = rd16(c, R_RIRBWP) & (c->corb_entries - 1);
        if (wp != c->rirb_rp) {
            int next_response = (c->rirb_rp + 1) & (c->corb_entries - 1);
            u32 response = c->rirb[next_response * 2];
            u32 response_ex = c->rirb[next_response * 2 + 1];
            HDA_DBG("command", command); HDA_DBG("rirb_wp", (u32)wp);
            HDA_DBG("response_ex", response_ex);
            c->rirb_rp = next_response;
            wr8(c, R_RIRBSTS, 1);
            /* NVIDIA can report ELD/presence changes asynchronously.  Such
             * unsolicited responses are not answers to this CORB command. */
            if (!hda_rirb_solicited(response_ex, codec)) {
                HDA_DBG("rirb_skipped", response);
                continue;
            }
            HDA_DBG("response", response);
            return response;
        }
        sleep_ms(1);
    }
    HDA_DBG("verb_timeout", command);
    HDA_DBG("timeout_corb_rp", rd16(c, R_CORBRP));
    HDA_DBG("timeout_corb_wp", rd16(c, R_CORBWP));
    HDA_DBG("timeout_rirb_wp", rd16(c, R_RIRBWP));
    HDA_DBG("timeout_rirb_rp", (u32)c->rirb_rp);
    return 0;
}

static int hda_codec(hda_controller_t *c) { return (int)(c - controllers); }

static hda_widget_t *widget(u16 nid)
{
    for (int i = 0; i < widget_count; i++) if (widgets[i].nid == nid) return &widgets[i];
    return NULL;
}

static void read_connections(hda_controller_t *c, int codec, hda_widget_t *w)
{
    u32 parameter = hda_verb(c, codec, w->nid, V_GET_PARAM, 0x0e);
    int long_form = !!(parameter & 0x80);
    int count = (int)(parameter & 0x7f);
    if (count > 32) count = 32;
    for (int at = 0; at < count; ) {
        u32 response = hda_verb(c, codec, w->nid, V_GET_CONN, (u32)at);
        if (long_form) {
            for (int j = 0; j < 2 && at < count; j++, at++)
                w->conn[at] = (u16)((response >> (j * 16)) & 0x7fffu);
        } else {
            for (int j = 0; j < 4 && at < count; j++, at++)
                w->conn[at] = (u16)((response >> (j * 8)) & 0x7fu);
        }
    }
    w->nconn = (u8)count;
}

static int find_dac(hda_controller_t *c, int codec, u16 nid, int depth)
{
    if (depth >= HDA_MAX_PATH) return -1;
    hda_widget_t *w = widget(nid);
    if (!w) return -1;
    if (w->type == 0) return nid;         /* audio output converter */
    if (w->type != 2 && w->type != 3 && w->type != 4) return -1;
    if (visited[nid]) return -1;
    visited[nid] = 1;
    for (int i = 0; i < w->nconn; i++) {
        hda_widget_t *next = widget(w->conn[i]);
        if (!next || (next->type != 0 && next->type != 2 && next->type != 3)) continue;
        int dac = find_dac(c, codec, next->nid, depth + 1);
        if (dac >= 0) {
            if (reverse_len < HDA_MAX_PATH) {
                reverse_path[reverse_len] = nid;
                reverse_connection[reverse_len] = (u8)i;
                reverse_len++;
            }
            visited[nid] = 0;
            return dac;
        }
    }
    visited[nid] = 0;
    return -1;
}

static void append_hex(char *name, int max, u32 value)
{
    char b[9]; int i = 0;
    const char *digits = "0123456789abcdef";
    if (!value) b[i++] = '0';
    while (value && i < 8) { b[i++] = digits[value & 15]; value >>= 4; }
    int n = (int)strlen(name);
    while (i && n < max - 1) name[n++] = b[--i];
    name[n] = 0;
}

static void probe_display_eld(hda_controller_t *c, hda_output_t *o, u32 pin_widget_caps)
{
    if (!hda_digital_pin_supported(pin_widget_caps, o->pin_caps)) return;
    u32 sense = hda_verb(c, o->codec, o->pin, V_GET_PIN_SENSE, 0);
    HDA_DBG("pin_sense", sense);
    if (!(sense & (1u << 30))) return;       /* graphics has not supplied ELD */
    u32 reported = hda_verb(c, o->codec, o->pin, V_GET_DIP_SIZE, 8);
    HDA_DBG("eld_size", reported);
    /* The established HDA workaround for a zero-sized ELD buffer is a bounded
     * 128-byte read.  Other undersized/oversized reports remain invalid. */
    if (!reported) reported = 128;
    if (reported < HDA_ELD_FIXED_BYTES || reported > 256) return;
    int size = (int)reported;
    if (size > 128) size = 128;             /* baseline + bounded monitor name */
    unsigned char eld[128];
    for (int i = 0; i < size; i++) {
        u32 value = hda_verb(c, o->codec, o->pin, V_GET_ELDD, (u32)i);
        if (!(value & (1u << 31))) return;  /* abort while graphics updates it */
        eld[i] = (unsigned char)value;
        if (i == 0 && !eld[i]) return;
    }
    int connection = 0;
    char monitor[HDA_ELD_MAX_NAME + 1];
    if (!hda_digital_parse_eld(eld, size, &connection, monitor, sizeof monitor)) return;
    o->eld_valid = 1; o->eld_connection = connection;
    strncpy(o->monitor, monitor, sizeof o->monitor - 1);
    o->monitor[sizeof o->monitor - 1] = 0;
}

static void name_output(hda_controller_t *c, hda_output_t *o)
{
    int nvidia = c->pci.vendor == 0x10de;
    o->name[0] = 0;
    if (o->displayport) strncpy(o->name, nvidia ? "NVIDIA HDA DP" : "HDA DisplayPort", sizeof o->name - 1);
    else if (o->digital && (o->pin_caps & HDA_PINCAP_HDMI)) strncpy(o->name, nvidia ? "NVIDIA HDA HDMI" : "HDA HDMI", sizeof o->name - 1);
    else if (o->digital) strncpy(o->name, nvidia ? "NVIDIA HDA digital" : "HDA digital PCM", sizeof o->name - 1);
    else if (o->device_kind == 1) strncpy(o->name, "HDA internal speaker PCM", sizeof o->name - 1);
    else if (o->device_kind == 2) strncpy(o->name, "HDA headphones PCM", sizeof o->name - 1);
    else strncpy(o->name, "HDA line-out PCM", sizeof o->name - 1);
    o->name[sizeof o->name - 1] = 0;
    strncat(o->name, " C", (u32)sizeof o->name - 1 - strlen(o->name));
    append_hex(o->name, sizeof o->name, (u32)o->codec);
    strncat(o->name, " P", (u32)sizeof o->name - 1 - strlen(o->name));
    append_hex(o->name, sizeof o->name, (u32)o->pin);
    if (hda_digital_pin_supported(o->digital ? (1u << 9) : 0, o->pin_caps)) {
        if (o->eld_valid) {
            strncat(o->name, " - ", (u32)sizeof o->name - 1 - strlen(o->name));
            strncat(o->name, o->monitor[0] ? o->monitor : "ELD valid",
                    (u32)sizeof o->name - 1 - strlen(o->name));
        } else {
            strncat(o->name, o->connection_override >= 0 ? " - manual no ELD" : " - no ELD",
                    (u32)sizeof o->name - 1 - strlen(o->name));
        }
    }
}

static void refresh_output_mode(hda_controller_t *c, hda_output_t *o)
{
    if (!hda_digital_pin_supported(o->digital ? (1u << 9) : 0, o->pin_caps)) return;
    o->eld_valid = 0; o->eld_connection = 0; o->monitor[0] = 0;
    /* NVIDIA HDA codecs commonly leave the digital pin/converter powered
     * down (D3) until something asks for D0. Pin Sense/ELD can read back
     * stale or empty on a pin that has never been powered, which looks
     * exactly like "no monitor/sink connected" even though the same port
     * is actively driving the display. Power the AFG, DAC and pin to D0
     * before trusting a presence/ELD read; codecs allow this before any
     * stream is configured, so this is safe to do just for probing too. */
    hda_verb(c, o->codec, o->afg, V_SET_POWER, 0);
    hda_verb(c, o->codec, o->dac, V_SET_POWER, 0);
    hda_verb(c, o->codec, o->pin, V_SET_POWER, 0);
    sleep_ms(5);
    probe_display_eld(c, o, o->digital ? (1u << 9) : 0);
    if (o->eld_valid || o->connection_override < 0)
        o->displayport = hda_digital_connection(o->eld_valid, o->eld_connection, o->pin_caps);
    else
        o->displayport = o->connection_override;
    name_output(c, o);
}

static void add_output(hda_controller_t *c, int codec, int afg, hda_widget_t *pin, int dac)
{
    if (hda_output_count >= HDA_MAX_OUTPUTS || reverse_len < 1 || reverse_len > HDA_MAX_PATH) return;
    hda_output_t *o = &hda_outputs[hda_output_count];
    memset(o, 0, sizeof *o);
    o->controller = hda_codec(c); o->codec = codec; o->afg = afg; o->dac = dac;
    o->pin = pin->nid; o->digital = !!(pin->caps & (1u << 9));
    o->connection_override = -1;
    HDA_DBG("output_pin", (u32)o->pin); HDA_DBG("output_dac", (u32)dac);
    o->device_kind = (int)((pin->config >> 12) & 15);
    o->path_len = reverse_len;
    for (int i = 0; i < reverse_len; i++) {
        o->path[i] = reverse_path[i]; o->connection[i] = reverse_connection[i];
        hda_widget_t *path_widget = widget(reverse_path[i]);
        o->path_type[i] = path_widget ? path_widget->type : 0xff;
        o->path_nconn[i] = path_widget ? path_widget->nconn : 0;
    }
    o->pin_caps = pin->pincaps;
    o->codec_vendor = hda_verb(c, codec, 0, V_GET_PARAM, 0);
    if (hda_digital_pin_supported(pin->caps, pin->pincaps)) refresh_output_mode(c, o);
    else name_output(c, o);

    int variants = hda_digital_pin_supported(pin->caps, pin->pincaps) ?
                   hda_digital_output_variants(o->eld_valid, o->pin_caps) : 1;
    if (variants == 2) {
        /* No valid ELD on a genuinely dual-mode pin: retain the automatic
         * fallback as one row and expose the other real mode as a second row. */
        o->connection_override = o->displayport;
        name_output(c, o);
    }
    hda_output_count++;
    if (variants == 2 && hda_output_count < HDA_MAX_OUTPUTS) {
        hda_output_t *other = &hda_outputs[hda_output_count];
        *other = *o;
        other->connection_override = !o->displayport;
        other->displayport = other->connection_override;
        name_output(c, other);
        hda_output_count++;
    }
}

static void enumerate_group(hda_controller_t *c, int codec, int afg)
{
    HDA_DBG("afg", (u32)afg);
    u32 sub = hda_verb(c, codec, afg, V_GET_PARAM, 4);
    HDA_DBG("subnodes", sub);
    int first = (int)((sub >> 16) & 0xff), count = (int)(sub & 0xff);
    if (!first || !count || first >= HDA_MAX_WIDGETS) return;
    if (count > HDA_MAX_WIDGETS - first) count = HDA_MAX_WIDGETS - first;
    widget_count = 0;
    memset(widgets, 0, sizeof(hda_widget_t) * HDA_MAX_WIDGETS);
    for (int i = 0; i < count; i++) {
        hda_widget_t *w = &widgets[widget_count];
        memset(w, 0, sizeof *w);
        w->nid = (u16)(first + i);
        w->caps = hda_verb(c, codec, w->nid, V_GET_PARAM, 9);
        w->type = (u8)((w->caps >> 20) & 15);
        if (w->type == 4) {
            w->pincaps = hda_verb(c, codec, w->nid, V_GET_PARAM, 0x0c);
            w->config = hda_verb(c, codec, w->nid, V_GET_CONFIG, 0);
        }
        read_connections(c, codec, w);
        widget_count++;
    }
    /* Analogue routes are offered first, then digital/HDMI/DP routes. */
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < widget_count; i++) {
        hda_widget_t *w = &widgets[i];
        if (w->type != 4 || !(w->pincaps & 0x10)) continue;
        int digital = !!(w->caps & (1u << 9));
        if (digital != pass) continue;
        if (((w->config >> 30) & 3) == 1) continue;  /* not connected */
        int kind = (int)((w->config >> 12) & 15);
        /* Linux HDMI discovery does not reject a real HDMI/DP pin merely
         * because firmware labelled its default device "other".  Keep the
         * stricter historical filter for analogue and non-display pins. */
        if (!hda_digital_pin_supported(w->caps, w->pincaps) &&
            kind != 0 && kind != 1 && kind != 2 && kind != 4 && kind != 5) continue;
        memset(visited, 0, sizeof visited); reverse_len = 0;
        int dac = find_dac(c, codec, w->nid, 0);
        if (dac >= 0) add_output(c, codec, afg, w, dac);
    }
}

static void controller_power_d0(pci_dev_t *d)
{
    if (!(pci_read32(d->bus, d->dev, d->fn, 0x04) & (1u << 20))) return;
    int at = (int)(pci_read32(d->bus, d->dev, d->fn, 0x34) & 0xffu);
    for (int steps = 0; steps < 48 && at >= 0x40; steps++) {
        u32 cap = pci_read32(d->bus, d->dev, d->fn, (u8)at);
        if ((cap & 0xffu) == 1) {             /* PCI Power Management */
            u16 pmcsr = pci_read16(d->bus, d->dev, d->fn, (u8)(at + 4));
            HDA_DBG("pci_pmcsr", pmcsr);
            if (pmcsr & 3) {
                pci_write16(d->bus, d->dev, d->fn, (u8)(at + 4), (u16)(pmcsr & ~3u));
                sleep_ms(10);                 /* D3 -> D0 before any MMIO access */
            }
            HDA_DBG("pci_power", pci_read16(d->bus, d->dev, d->fn, (u8)(at + 4)) & 3);
            return;
        }
        at = (int)((cap >> 8) & 0xffu);
    }
}

static int controller_init(hda_controller_t *c, pci_dev_t *d)
{
    memset(c, 0, sizeof *c); c->output = -1; c->pci = *d;
    controller_power_d0(d);
    if (pci_bar_is_io(d, 0)) return -1;
    u32 raw = pci_read32(d->bus, d->dev, d->fn, 0x10);
    int is64 = ((raw >> 1) & 3) == 2;
    u32 saved[2], moved = 0;
    if (is64 && pci_read32(d->bus, d->dev, d->fn, 0x14))
        moved = pci_bar_move_low(d, 0x10, saved);         /* above 4 GB (UEFI) */
    else if (!(raw & ~0xFu))
        moved = pci_bar_assign(d, 0x10, saved);           /* never assigned (hidden NVIDIA function) */
    u32 bar = pci_bar(d, 0);
    HDA_DBG("bar", bar);
    if (!bar || (is64 && pci_read32(d->bus, d->dev, d->fn, 0x14))) {
        if (moved) pci_bar_restore(d, 0x10, saved);
        return -1;
    }
    c->mmio = (volatile u8 *)bar;
    pci_enable_bus_master(d);
    u16 gcap = rd16(c, R_GCAP);
    int inputs = (gcap >> 8) & 15, outputs = (gcap >> 12) & 15;
    HDA_DBG("gcap", gcap);
    if (gcap == 0xFFFF || !outputs || inputs + outputs > 30) {
        if (moved) pci_bar_restore(d, 0x10, saved);
        return -1;
    }
    if (moved) kprintf("HDA %x:%x: registers placed at %x\n", d->vendor, d->device, bar);
    int reset_result = hda_reset(c); HDA_DBG("reset", (u32)reset_result);
    if (reset_result < 0) return -1;
    int rings_result = hda_rings(c); HDA_DBG("rings", (u32)rings_result);
    if (rings_result < 0) return -1;
    c->sd = R_SD_BASE + inputs * 0x20;
    c->stream_tag = 1;
    c->present = 1;
    u16 codecs = rd16(c, R_STATESTS);
    HDA_DBG("state", codecs);
    int before = hda_output_count;
    for (int codec = 0; codec < 15; codec++) {
        if (!(codecs & (1u << codec))) continue;
        u32 sub = hda_verb(c, codec, 0, V_GET_PARAM, 4);
        HDA_DBG("root_subnodes", sub);
        int first = (int)((sub >> 16) & 0xff), count = (int)(sub & 0xff);
        if (!first || !count || count > 16) continue;
        for (int group = 0; group < count; group++) {
            int afg = first + group;
            u32 type = hda_verb(c, codec, afg, V_GET_PARAM, 5);
            HDA_DBG("group_type", type);
            if ((type & 0xff) == 1) enumerate_group(c, codec, afg);
        }
    }
    return hda_output_count > before ? 0 : -1;
}

int hda_init(void)
{
    hda_output_count = 0; hda_controller_count = 0;
    if (!widgets) widgets = (hda_widget_t *)kmalloc(sizeof(hda_widget_t) * HDA_MAX_WIDGETS);
    if (!widgets) return 0;
    /* NVIDIA cards: make sure the HDMI/DP audio function is on the bus */
    if (pci_nvidia_hda_enable()) sleep_ms(20);
    for (int index = 0; index < 6 && hda_controller_count < HDA_MAX_CONTROLLERS; index++) {
        pci_dev_t d;
        if (!pci_find_class(0x04, 0x03, 0xff, index, &d)) break;
        HDA_DBG("controller", (u32)index);
        hda_controller_t *c = &controllers[hda_controller_count];
        if (controller_init(c, &d) == 0) hda_controller_count++;
    }
    return hda_output_count;
}

const char *hda_output_name(int index)
{
    return index >= 0 && index < hda_output_count ? hda_outputs[index].name : "unknown HDA output";
}

static hda_controller_t *output_controller(int index)
{
    if (index < 0 || index >= hda_output_count) return NULL;
    int ci = hda_outputs[index].controller;
    return ci >= 0 && ci < hda_controller_count ? &controllers[ci] : NULL;
}

void hda_refresh_output(int index)
{
    hda_controller_t *c = output_controller(index);
    if (!c || c->active) return;
    refresh_output_mode(c, &hda_outputs[index]);
}

/* Analogue pins have no presence/ELD concept and are treated as always
 * usable. A digital (HDMI/DisplayPort) pin is only confirmed connected once
 * the far side (monitor/receiver) has actually supplied a valid ELD block;
 * without that, writing PCM to it is routing audio into a disconnected or
 * sleeping digital sink, which is indistinguishable from "no sound" to the
 * user. This lets the default output be chosen automatically instead of
 * requiring a manual pick from the Sound settings list. */
int hda_output_connected(int index)
{
    if (index < 0 || index >= hda_output_count) return 0;
    hda_output_t *o = &hda_outputs[index];
    if (!hda_digital_pin_supported(o->digital ? (1u << 9) : 0, o->pin_caps)) return 1;
    return o->eld_valid;
}

static void set_output_amp(hda_controller_t *c, int codec, int nid, int input, int connection)
{
    u32 widget_caps = hda_verb(c, codec, nid, V_GET_PARAM, 9);
    if (input ? !(widget_caps & 0x02) : !(widget_caps & 0x04)) return;
    u32 caps = hda_verb(c, codec, nid, V_GET_PARAM, input ? 0x0d : 0x12);
    /* Amp capabilities: bits 6:0 = offset (the step that is exactly 0 dB),
     * bits 14:8 = number of steps (maximum boost). Using the step count put
     * many codecs at their MAXIMUM gain (+20..+30 dB): quiet at 5% and
     * suddenly deafening at 10%. Always use the 0 dB offset. */
    u32 gain = caps & 0x7f;                 /* offset 0 means step 0 already is 0 dB: never fall back to the maximum */
    u32 payload = input ? 0x7000u : 0xb000u;
    if (input) payload |= ((u32)connection & 15u) << 8;
    payload |= gain;
    hda_verb(c, codec, nid, V_SET_AMP, payload);
}

static void configure_digital_packets(hda_controller_t *c, hda_output_t *o, u32 dac_caps)
{
    if (!hda_digital_pin_supported(o->digital ? (1u << 9) : 0, o->pin_caps) ||
        !(dac_caps & (1u << 9))) return;

    /* Stereo CA=0 is FL/FR.  Set converter count and the complete ASP map;
     * unused slots select the mute channel 0xf, as in the HDA HDMI core. */
    hda_verb(c, o->codec, o->dac, V_SET_CHAN_COUNT, 1);
    for (int slot = 0; slot < 8; slot++) {
        int channel = slot < 2 ? slot : 0x0f;
        hda_verb(c, o->codec, o->pin, V_SET_CHAN_SLOT,
                 (u32)((channel << 4) | slot));
    }

    unsigned char frame[HDA_AUDIO_INFOFRAME_BYTES];
    int nvidia_codec = (o->codec_vendor >> 16) == 0x10de;
    if (!hda_digital_infoframe(frame, o->displayport, nvidia_codec, 2)) return;
    /* DIP writes belong to the digital Pin Widget, not the analogue DAC.
     * Stop transmission, replace all nine bytes, then request best-effort
     * transmission.  NVIDIA DP uses its own layout inside the same helper. */
    hda_verb(c, o->codec, o->pin, V_SET_DIP_INDEX, 0);
    hda_verb(c, o->codec, o->pin, V_SET_DIP_XMIT, 0);
    hda_verb(c, o->codec, o->pin, V_SET_DIP_INDEX, 0);
    for (int i = 0; i < HDA_AUDIO_INFOFRAME_BYTES; i++)
        hda_verb(c, o->codec, o->pin, V_SET_DIP_DATA, frame[i]);
    hda_verb(c, o->codec, o->pin, V_SET_DIP_INDEX, 0);
    hda_verb(c, o->codec, o->pin, V_SET_DIP_XMIT, 0xc0);
    HDA_DBG("dip_xmit", hda_verb(c, o->codec, o->pin, V_GET_DIP_XMIT, 0));
}

static void disable_digital_route(hda_controller_t *c, hda_output_t *o)
{
    if (!o->digital) return;
    if (hda_digital_pin_supported(1u << 9, o->pin_caps))
        hda_verb(c, o->codec, o->pin, V_SET_DIP_XMIT, 0);
    hda_verb(c, o->codec, o->pin, V_SET_PIN, 0);
    hda_verb(c, o->codec, o->dac, V_SET_STREAM, 0);
}

static void disable_other_digital_routes(hda_controller_t *c, hda_output_t *selected)
{
    /* GeForce codecs can have fewer converters than pins.  Do not leave a
     * previously selected pin/converter listening to the reused stream ID. */
    for (int i = 0; i < hda_output_count; i++) {
        hda_output_t *other = &hda_outputs[i];
        if (other == selected || other->controller != selected->controller ||
            other->codec != selected->codec) continue;
        disable_digital_route(c, other);
    }
}

static int configure_path(hda_controller_t *c, hda_output_t *o)
{
    disable_other_digital_routes(c, o);
    hda_verb(c, o->codec, o->afg, V_SET_POWER, 0);
    hda_verb(c, o->codec, o->dac, V_SET_POWER, 0);
    set_output_amp(c, o->codec, o->dac, 0, 0);
    hda_verb(c, o->codec, o->dac, V_SET_FORMAT, HDA_FMT_48K_16_STEREO);
    hda_verb(c, o->codec, o->dac, V_SET_STREAM, (u32)(c->stream_tag << 4));
    /* DigEn belongs to every digital converter node in the selected route.
     * Without it the DAC can have a valid stream/format and still block all
     * digital samples.  The analogue path must not receive this verb. */
    u32 dac_caps = hda_verb(c, o->codec, o->dac, V_GET_PARAM, 9);
    if (o->digital && (dac_caps & (1u << 9))) {
        hda_verb(c, o->codec, o->dac, V_SET_DIGITAL1, 1);
        HDA_DBG("digital_dac", (u32)o->dac);
    }
    for (int i = o->path_len - 1; i >= 0; i--) {
        int nid = o->path[i], connection = o->connection[i];
        hda_verb(c, o->codec, nid, V_SET_POWER, 0);
        /* Selector widgets and multi-input Pin Complexes both need an
         * explicit connection index; firmware's previous selection is not
         * necessarily the converter chosen for this output. */
        if (o->path_type[i] == 3 || (o->path_type[i] == 4 && o->path_nconn[i] > 1))
            hda_verb(c, o->codec, nid, V_SET_SELECT, (u32)connection);
        if (o->path_type[i] == 2 || o->path_type[i] == 3) {
            set_output_amp(c, o->codec, nid, 1, connection);
            set_output_amp(c, o->codec, nid, 0, 0);
        }
    }
    u32 pin_control = o->device_kind == 2 ? 0xc0 : 0x40;
    set_output_amp(c, o->codec, o->pin, 0, 0);
    hda_verb(c, o->codec, o->pin, V_SET_PIN, pin_control);
    if (o->pin_caps & 0x10000) hda_verb(c, o->codec, o->pin, V_SET_EAPD, 2);
    /* A digital Pin Widget is another converter node: DigEn gates passage
     * through this node too.  o->digital came from its Audio Widget Caps. */
    if (o->digital) {
        hda_verb(c, o->codec, o->pin, V_SET_DIGITAL1, 1);
        HDA_DBG("digital_pin", (u32)o->pin);
    }
    configure_digital_packets(c, o, dac_caps);
    sleep_ms(10);
    return 0;
}

static int stream_reset(hda_controller_t *c)
{
    int sd = c->sd;
    wr8(c, sd + SD_CTL, rd8(c, sd + SD_CTL) & ~2u);
    wr8(c, sd + SD_CTL, 1);
    for (int i = 0; i < 100 && !(rd8(c, sd + SD_CTL) & 1); i++) sleep_ms(1);
    if (!(rd8(c, sd + SD_CTL) & 1)) return -1;
    wr8(c, sd + SD_CTL, 0);
    for (int i = 0; i < 100 && (rd8(c, sd + SD_CTL) & 1); i++) sleep_ms(1);
    if (rd8(c, sd + SD_CTL) & 1) return -1;
    wr8(c, sd + SD_STS, 0x1c);
    return 0;
}

int hda_open(int index, int rate, int channels)
{
    hda_controller_t *c = output_controller(index);
    if (!c || c->active || rate < 8000 || rate > 96000 || (channels != 1 && channels != 2)) return -1;
    for (int i = 0; i < hda_controller_count; i++) if (controllers[i].active) return -1;
    /* ELD is supplied by the graphics side and may become valid after the
     * initial kernel scan.  Re-read it immediately before programming PCM. */
    hda_refresh_output(index);
    if (!c->pcm) c->pcm = (i16 *)hda_dma(HDA_RING_BYTES, 128);
    if (!c->bdl) c->bdl = (hda_bdl_t *)hda_dma(HDA_BUFS * sizeof(hda_bdl_t), 1024);
    if (!c->pcm || !c->bdl || stream_reset(c) < 0) return -1;
    memset(c->pcm, 0, HDA_RING_BYTES);
    for (int i = 0; i < HDA_BUFS; i++) {
        c->bdl[i].address = (u32)(c->pcm + i * HDA_FRAMES * 2);
        c->bdl[i].high = 0; c->bdl[i].length = HDA_BUF_BYTES; c->bdl[i].control = 0;
    }
    __sync_synchronize();
    wr32(c, c->sd + SD_BDPL, (u32)c->bdl); wr32(c, c->sd + SD_BDPU, 0);
    wr32(c, c->sd + SD_CBL, HDA_RING_BYTES);
    wr16(c, c->sd + SD_LVI, HDA_BUFS - 1);
    wr16(c, c->sd + SD_FMT, HDA_FMT_48K_16_STEREO);
    wr8(c, c->sd + SD_CTL + 2, (u8)((rd8(c, c->sd + SD_CTL + 2) & 15) | (c->stream_tag << 4)));
    c->active = 1; c->output = index; c->running = c->paused = 0;
    c->head = c->tail = c->partial = c->queued = c->last_pos = 0;
    c->channels = channels; c->phase = 0;
    c->step = (u32)(rate / 48000) * 65536u + (u32)(rate % 48000) * 65536u / 48000u;
    configure_path(c, &hda_outputs[index]);
    return c->step ? 0 : -1;
}

static void hda_retire(hda_controller_t *c)
{
    if (!c->running) return;
    u32 pos = rd32(c, c->sd + SD_LPIB);
    if (pos >= HDA_RING_BYTES) pos = 0;
    u32 bytes = (pos - (u32)c->last_pos) & (HDA_RING_BYTES - 1);
    int done = (int)(bytes / HDA_BUF_BYTES);
    if (done >= c->queued) {
        /* Underrun: the engine played everything we had and would now run
         * ahead of the writer, replaying and tearing the ring. Stop it and
         * start the next data at position 0 again. */
        wr8(c, c->sd + SD_CTL, 0);
        if (c->partial)
            memcpy(c->pcm, c->pcm + c->head * HDA_FRAMES * 2,
                   (size_t)c->partial * 2 * sizeof(i16));
        int keep = c->partial * 2;
        memset(c->pcm + keep, 0, HDA_RING_BYTES - (size_t)keep * sizeof(i16));
        stream_reset(c);
        wr32(c, c->sd + SD_BDPL, (u32)c->bdl); wr32(c, c->sd + SD_BDPU, 0);
        wr32(c, c->sd + SD_CBL, HDA_RING_BYTES);
        wr16(c, c->sd + SD_LVI, HDA_BUFS - 1);
        wr16(c, c->sd + SD_FMT, HDA_FMT_48K_16_STEREO);
        wr8(c, c->sd + SD_CTL + 2, (u8)((rd8(c, c->sd + SD_CTL + 2) & 15) | (c->stream_tag << 4)));
        c->running = 0;
        c->head = c->tail = c->queued = c->last_pos = 0;
        return;
    }
    for (int i = 0; i < done; i++) {
        memset(c->pcm + c->tail * HDA_FRAMES * 2, 0, HDA_BUF_BYTES);
        c->tail = (c->tail + 1) & (HDA_BUFS - 1);
    }
    c->queued -= done;
    c->last_pos = (c->last_pos + done * HDA_BUF_BYTES) & (HDA_RING_BYTES - 1);
}

int hda_buffered_ms(int index)
{
    hda_controller_t *c = output_controller(index);
    if (!c || !c->active || c->output != index) return 0;
    hda_retire(c);
    return (int)((u32)c->queued * HDA_FRAMES * 1000u / 48000u);
}

static void hda_queue(hda_controller_t *c)
{
    c->head = (c->head + 1) & (HDA_BUFS - 1);
    c->queued++; c->partial = 0;
    __sync_synchronize();
    if (!c->running && !c->paused) {
        c->last_pos = (int)(rd32(c, c->sd + SD_LPIB) % HDA_RING_BYTES);
        wr8(c, c->sd + SD_CTL, (u8)(rd8(c, c->sd + SD_CTL) | 2));
        c->running = 1;
    }
}

static i16 hda_interpolate(i16 a, i16 b, u32 fraction)
{
    i32 wa = (i32)(65536u - fraction), wb = (i32)fraction;
    i32 value = ((i32)a * wa + (i32)b * wb) >> 16;
    /* perceptual curve: percent^2 so 50% is about -12 dB instead of -6 dB,
     * and 5% is very quiet but 10% is not a jump in loudness. 70% max so
     * there is always headroom before the monitor/amp clips. */
    i32 g = (i32)hda_volume * (i32)hda_volume;      /* 0..10000 */
    return (i16)(value * g / 10000 * 7 / 10);
}

int hda_write(int index, const i16 *input, int frames)
{
    hda_controller_t *c = output_controller(index);
    if (!c || !c->active || c->output != index || frames < 0 || (frames && !input)) return -1;
    if (c->paused) return 0;
    if (!frames) {
        if (!input && c->partial) {
            i16 *tail = c->pcm + (c->head * HDA_FRAMES + c->partial) * 2;
            memset(tail, 0, (size_t)(HDA_FRAMES - c->partial) * 2 * sizeof(i16));
            hda_queue(c);
        }
        return 0;
    }
    hda_retire(c);
    while (c->queued < HDA_BUFS) {
        u32 at = (u32)(c->phase >> 16);
        if (at + 1 >= (u32)frames) break;
        u32 fraction = (u32)c->phase & 0xffff;
        i16 *out = c->pcm + (c->head * HDA_FRAMES + c->partial) * 2;
        if (c->channels == 2) {
            out[0] = hda_interpolate(input[at * 2], input[at * 2 + 2], fraction);
            out[1] = hda_interpolate(input[at * 2 + 1], input[at * 2 + 3], fraction);
        } else {
            i16 sample = hda_interpolate(input[at], input[at + 1], fraction);
            out[0] = out[1] = sample;
        }
        c->phase += c->step;
        if (++c->partial == HDA_FRAMES) hda_queue(c);
    }
    u32 used = (u32)(c->phase >> 16);
    if (used > (u32)frames) used = (u32)frames;
    c->phase -= (u64)used << 16;
    return (int)used;
}

void hda_pause(int index, int paused)
{
    hda_controller_t *c = output_controller(index);
    if (!c || !c->active || c->output != index) return;
    paused = !!paused;
    if (c->paused == paused) return;
    c->paused = paused;
    if (c->running) {
        u8 control = rd8(c, c->sd + SD_CTL);
        wr8(c, c->sd + SD_CTL, paused ? control & ~2u : control | 2u);
    }
}

void hda_close(int index)
{
    hda_controller_t *c = output_controller(index);
    if (!c || !c->active || c->output != index) return;
    wr8(c, c->sd + SD_CTL, 0);
    stream_reset(c);
    hda_output_t *o = &hda_outputs[index];
    if (o->digital) disable_digital_route(c, o);
    else hda_verb(c, o->codec, o->dac, V_SET_STREAM, 0);
    c->active = c->running = c->paused = 0;
    c->output = -1; c->queued = c->partial = 0;
}

void hda_set_volume(int percent)
{
    if (percent < 0) percent = 0; else if (percent > 100) percent = 100;
    hda_volume = percent;
}

/* PCI vendor of the controller behind an output (0x10de: on the NVIDIA
 * card itself, i.e. HDMI/DisplayPort sound through the graphics card) */
int hda_output_vendor(int index)
{
    hda_controller_t *c = output_controller(index);
    return c ? c->pci.vendor : 0;
}

/* 1 for an HDMI/DisplayPort route, 0 for analogue */
int hda_output_digital(int index)
{
    return index >= 0 && index < hda_output_count ? hda_outputs[index].digital != 0 : 0;
}

/* the monitor name a connected HDMI/DP sink reported in its ELD, or "" */
const char *hda_output_monitor(int index)
{
    return index >= 0 && index < hda_output_count && hda_outputs[index].eld_valid ? hda_outputs[index].monitor : "";
}

int hda_output_total(void) { return hda_output_count; }
