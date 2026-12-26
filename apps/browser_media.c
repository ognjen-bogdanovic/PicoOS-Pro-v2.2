/* Streaming MP4/H.264/AAC playback core for the PicoOS Browser. */
#include "picoapp.h"
#include "browser_media.h"
#include "media_aac.h"
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define MINIMP4_IMPLEMENTATION
#include "minimp4.h"
#include "edge264.h"
#include "browser_frag.h"
#include "pico_cpu.h"
#include "browser_simd.h"

#define VIDEO_QUEUE 16
/* If the decoder starves while the visible frame is this far behind the
 * shared media clock, resume at a real MP4 sync sample instead of stretching
 * the whole movie to decoder throughput. */
#define VIDEO_CATCHUP_LATE_MS 750
#define VIDEO_CATCHUP_HOLD_MS 1200
#define AUDIO_RING_SHORTS (44100 * 2 * 2) /* two seconds of stereo PCM */
/* Do not freeze playback merely because decode-ahead needs a network chunk.
 * Below this combined software+DMA headroom, buffering is genuine and keeps
 * the shared media clock from running ahead of audible PCM. */
#define AUDIO_STARVATION_GUARD_MS 250

typedef struct {
    const unsigned char *data;
    size_t size;
    browser_media_read_fn read;
    void *token;
    int io_failed, io_pending;
} reader_t;
typedef struct {
    unsigned char *yuv;
    int64_t pts;
    int used;
} video_slot_t;

struct browser_media {
    reader_t reader;
    MP4D_demux_t mp4;
    int mp4_opened;
    unsigned vtrack, atrack;
    int have_audio;
    Edge264Decoder *dec;
    unsigned char *sample;
    unsigned sample_cap, sample_bytes, sample_pos;
    unsigned video_index;
    int sample_loaded, video_eos, failed;
    video_slot_t slots[VIDEO_QUEUE];
    int queue[VIDEO_QUEUE], qcount, current;
    int width, height, cw, ch, frame_bytes;
    unsigned presented, dropped, seeks;
    unsigned catchup_hold_until;
    int64_t duration_units;
    unsigned duration_ms, start_ms, paused_ms;
    int paused;
    /* Only a reader's explicit would-block result freezes the shared clock.
     * Slow decoding still follows wall time and uses GOP catch-up. */
    int buffering;
    unsigned buffering_ms;
    /* Update 4: resume hysteresis.  The range cache tells us when enough
     * data is ahead of the play position; until then playback stays paused
     * once instead of stuttering on every chunk boundary. */
    int (*ready)(void *token);
    unsigned buffering_wall, buffer_events;
    int cpu_wanted;      /* decode-ahead has work that needs no network */

    /* Round 6: DASH (fragmented MP4, separate video and audio streams, the
     * way YouTube serves 480p/720p/1080p).  For a progressive MP4, amp/ar
     * simply point at mp4/reader. */
    int dash;
    frag_track_t vf, af;
    reader_t areader;
    MP4D_demux_t amp4;
    int amp4_opened;
    MP4D_demux_t *amp;
    reader_t *ar;
    int64_t audio_skip_until;   /* after a seek: AAC frames before this are dropped */
    int64_t audio_trim_units;   /* progressive: audio edit-list start (encoder priming) */
    unsigned audio_trim_frames; /* PCM frames still to drop from the decoder output */
    int audio_trim_pending;     /* audio_trim_units not yet converted to frames */
    int64_t dash_shift;         /* pts = dts + cts - dash_shift (edit list or first cts) */

    media_aac_t aac;
    int aac_ready, audio_device, audio_eos, audio_flushed;
    unsigned audio_index, audio_out_frames;
    unsigned char *aframe;
    unsigned aframe_cap;
    short *aring;
    unsigned ar_r, ar_w, ar_count;
    unsigned afreq, achannels;
    char status[96];
};

static void copy_text(char *dst, const char *src, int max)
{
    int i = 0;
    if (max <= 0) return;
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static void status(browser_media_t *m, const char *s) { copy_text(m->status, s, sizeof m->status); }
static int read_mem(int64_t offset, void *buffer, size_t size, void *token)
{
    reader_t *r = token;
    if (offset < 0 || (uint64_t)offset > r->size || size > r->size - (size_t)offset) return 1;
    if (r->read) {
        int rc = r->read((long long)offset, buffer, size, r->token);
        if (rc == 2) { r->io_pending = 1; return 2; }
        if (rc) { r->io_failed = 1; return 1; }
        return 0;
    }
    memcpy(buffer, r->data + (size_t)offset, size);
    return 0;
}
static int64_t sample_pts(MP4D_track_t *tr, unsigned index, unsigned timestamp)
{
    int64_t offset = 0;
    if (tr->composition_offset_count > index && tr->composition_offset)
        offset = tr->composition_offset[index];
    return (int64_t)(unsigned)timestamp + offset - tr->edit_media_time;
}
static unsigned units_ms(browser_media_t *m, int64_t units)
{
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (units <= 0 || !tr->timescale) return 0;
    return (unsigned)(units * 1000 / tr->timescale);
}
static int64_t position_units(browser_media_t *m, unsigned ms)
{
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    return (int64_t)ms * tr->timescale / 1000;
}

/* --------------------------------------------------------- video queue -- */
/* Decoded frames are copied into at most VIDEO_QUEUE slots, but never more
 * than ~28 MiB of them (1080p: 9 frames, 720p and smaller: all 16). */
#define VIDEO_QUEUE_BYTES (28u * 1024 * 1024)
static int free_slot(browser_media_t *m)
{
    int n = VIDEO_QUEUE;
    if (m->frame_bytes > 0) {
        n = (int)(VIDEO_QUEUE_BYTES / (unsigned)m->frame_bytes);
        if (n > VIDEO_QUEUE) n = VIDEO_QUEUE;
        if (n < 5) n = 5;
    }
    for (int i = 0; i < n; i++) if (!m->slots[i].used) return i;
    return -1;
}
static int store_frame(browser_media_t *m, const Edge264Frame *f)
{
    if (f->bit_depth_Y != 8 || f->bit_depth_C != 8 ||
        f->width_Y <= 0 || f->height_Y <= 0 || f->width_Y > 1920 || f->height_Y > 1088 ||
        (f->width_Y & 1) || (f->height_Y & 1) ||
        f->width_C != f->width_Y / 2 || f->height_C != f->height_Y / 2) return -1;
    int s = free_slot(m);
    if (s < 0) return 1;
    if (!m->width) {
        m->width = f->width_Y; m->height = f->height_Y;
        m->cw = f->width_C; m->ch = f->height_C;
        m->frame_bytes = m->width * m->height + 2 * m->cw * m->ch;
    }
    if (f->width_Y != m->width || f->height_Y != m->height) return -1;
    video_slot_t *slot = &m->slots[s];
    if (!slot->yuv) {
        slot->yuv = malloc(m->frame_bytes);
        if (!slot->yuv) return -1;
    }
    for (int y = 0; y < m->height; y++)
        memcpy(slot->yuv + y * m->width, f->samples[0] + y * f->stride_Y, m->width);
    unsigned char *u = slot->yuv + m->width * m->height;
    unsigned char *v = u + m->cw * m->ch;
    for (int y = 0; y < m->ch; y++) {
        memcpy(u + y * m->cw, f->samples[1] + y * f->stride_C, m->cw);
        memcpy(v + y * m->cw, f->samples[2] + y * f->stride_C, m->cw);
    }
    slot->pts = f->presentation_timestamp;
    slot->used = 1;
    int at = m->qcount;
    while (at > 0 && m->slots[m->queue[at - 1]].pts > slot->pts) {
        m->queue[at] = m->queue[at - 1]; at--;
    }
    m->queue[at] = s; m->qcount++;
    return 0;
}
static int drain_video(browser_media_t *m)
{
    while (free_slot(m) >= 0) {
        Edge264Frame frame;
        int r = edge264_get_frame(m->dec, &frame, 0);
        if (r == ENOMSG) return 0;
        if (r != 0) return -1;
        int stored = store_frame(m, &frame);
        if (stored < 0) return -1;
        if (stored > 0) return 0;
    }
    return 0;
}
static int decode_nal(browser_media_t *m, const unsigned char *nal, const unsigned char *end)
{
    for (int attempt = 0; attempt < 64; attempt++) {
        int r = edge264_decode_NAL(m->dec, nal, end, NULL, NULL);
        if (drain_video(m)) return -1;
        if (r != ENOBUFS) return r;
        if (free_slot(m) < 0) return ENOBUFS;
    }
    return ENOBUFS;
}
/* The current video sample: 0 ok, 1 end of stream, 2 would block, -1 error. */
static int video_sample(browser_media_t *m, int64_t *offset, unsigned *bytes, int64_t *pts)
{
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (m->dash) {
        frag_sample_t fs; int64_t dts;
        int r = frag_peek(&m->vf, read_mem, &m->reader, &fs, &dts);
        if (r == 2) return 2;
        if (r) return r == 1 ? 1 : -1;
        *offset = fs.offset; *bytes = fs.size;
        *pts = dts + fs.cts - m->dash_shift;
        (void)tr;
        return 0;
    }
    if (m->video_index >= tr->sample_count) return 1;
    unsigned b, timestamp, duration;
    MP4D_file_offset_t off = MP4D_frame_offset(&m->mp4, m->vtrack, m->video_index, &b, &timestamp, &duration);
    *offset = (int64_t)off; *bytes = b;
    *pts = sample_pts(tr, m->video_index, timestamp);
    return 0;
}
static int audio_sample(browser_media_t *m, int64_t *offset, unsigned *bytes, int64_t *dts, unsigned *dur)
{
    MP4D_track_t *tr = &m->amp->track[m->atrack];
    if (m->dash) {
        frag_sample_t fs;
        int r = frag_peek(&m->af, read_mem, m->ar, &fs, dts);
        if (r == 2) return 2;
        if (r) return r == 1 ? 1 : -1;
        *offset = fs.offset; *bytes = fs.size; *dur = fs.duration;
        return 0;
    }
    if (m->audio_index >= tr->sample_count) return 1;
    unsigned b, timestamp, duration;
    MP4D_file_offset_t off = MP4D_frame_offset(m->amp, m->atrack, m->audio_index, &b, &timestamp, &duration);
    *offset = (int64_t)off; *bytes = b; *dts = timestamp; *dur = duration;
    return 0;
}
static void audio_advance(browser_media_t *m)
{
    m->audio_index++;
    if (m->dash) frag_next(&m->af);
}

/* 0 = progress/done, 1 = output queue full, 2 = source buffering,
 * -1 = malformed/decoder error.  A would-block read leaves sample_loaded,
 * sample_pos and video_index untouched, so exactly the same sample is retried. */
static int video_kick(browser_media_t *m)
{
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (m->video_eos == 2) return drain_video(m) ? -1 : 0;
    if (!m->sample_loaded && !m->video_eos) {
        int64_t offset, pts; unsigned bytes;
        int vs = video_sample(m, &offset, &bytes, &pts);
        if (vs == 1) { m->video_eos = 1; return 0; }
        if (vs == 2) return 2;
        if (vs < 0) return -1;
        if (!bytes || bytes > 4 * 1024 * 1024 || offset < 0 || (uint64_t)offset > m->reader.size ||
            bytes > m->reader.size - (size_t)offset)
            return -1;
        if (bytes > m->sample_cap) {
            unsigned char *p = realloc(m->sample, bytes);
            if (!p) return -1;
            m->sample = p; m->sample_cap = bytes;
        }
        int read_result = read_mem(offset, m->sample, bytes, &m->reader);
        if (read_result == 2) return 2;
        if (read_result) return -1;
        m->sample_bytes = bytes; m->sample_pos = 0; m->sample_loaded = 1;
        edge264_set_presentation_timestamp(m->dec, pts);
    }
    if (m->video_eos) {
        static const unsigned char eos = 0;
        int r = decode_nal(m, &eos, &eos);
        if (r == ENODATA) {
            m->video_eos = 2;
            return drain_video(m) ? -1 : 0;
        }
        if (r == ENOBUFS) return 1;
        return r == 0 ? 0 : -1;
    }
    unsigned ls = tr->avc_nal_length_size;
    if (ls != 1 && ls != 2 && ls != 4) return -1;
    while (m->sample_pos < m->sample_bytes) {
        if (m->sample_bytes - m->sample_pos < ls) return -1;
        unsigned pos = m->sample_pos, bytes = 0;
        for (unsigned j = 0; j < ls; j++) bytes = (bytes << 8) | m->sample[pos + j];
        if (!bytes || bytes > m->sample_bytes - pos - ls) return -1;
        int r = decode_nal(m, m->sample + pos + ls, m->sample + pos + ls + bytes);
        if (r == ENOBUFS) return 1; /* resume with this same NAL later */
        if (r != 0) return -1;
        m->sample_pos = pos + ls + bytes;
    }
    m->sample_loaded = 0; m->video_index++;
    if (m->dash) frag_next(&m->vf);
    return 0;
}
static int decoder_parameters(browser_media_t *m)
{
    int r = 0;
    for (int pass = 0; pass < 2 && !r; pass++) {
        for (int i = 0;; i++) {
            int bytes = 0;
            const unsigned char *nal = pass ? MP4D_read_pps(&m->mp4, m->vtrack, i, &bytes)
                                            : MP4D_read_sps(&m->mp4, m->vtrack, i, &bytes);
            if (!nal) break;
            if (bytes <= 0 || (r = decode_nal(m, nal, nal + bytes)) != 0) break;
        }
    }
    return r;
}

/* Resume near the shared clock when decoding, rather than presentation, is
 * the bottleneck. A decode-time binary search finds the nearby GOP; ctts is
 * then checked so the selected sync sample is not already in the past. */
static int catchup_seek(browser_media_t *m, unsigned position_ms)
{
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (m->current < 0 || m->qcount || m->video_eos == 2 ||
        position_ms < m->catchup_hold_until) return 0;
    unsigned current_ms = units_ms(m, m->slots[m->current].pts);
    if (position_ms < current_ms || position_ms - current_ms < VIDEO_CATCHUP_LATE_MS)
        return 0;

    int64_t target = position_units(m, position_ms);
    if (m->dash) {
        int seg = frag_find(&m->vf, target + m->dash_shift, 1);
        if (seg >= 0 && seg <= m->vf.seg_i) {
            m->catchup_hold_until = position_ms + VIDEO_CATCHUP_HOLD_MS;
            return 0;
        }
        for (int i = 0; i < m->qcount; i++) m->slots[m->queue[i]].used = 0;
        m->dropped += (unsigned)m->qcount;
        m->qcount = 0;
        m->sample_loaded = 0; m->sample_pos = m->sample_bytes = 0;
        edge264_flush(m->dec);
        if (seg < 0) { frag_seek(&m->vf, -1); m->video_eos = 2; }
        else {
            frag_seek(&m->vf, seg); m->video_eos = 0;
            if (decoder_parameters(m)) return -1;
        }
        m->seeks++;
        m->catchup_hold_until = position_ms + VIDEO_CATCHUP_HOLD_MS;
        return 1;
    }
    int64_t wanted64 = target + tr->edit_media_time;
    unsigned wanted = wanted64 > 0 ? (wanted64 > 0xffffffffll ? 0xffffffffu : (unsigned)wanted64) : 0;
    unsigned lo = 0, hi = tr->sample_count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2, dts = 0;
        MP4D_sample_time(&m->mp4, m->vtrack, mid, &dts, NULL);
        if (dts < wanted) lo = mid + 1; else hi = mid;
    }
    int candidate = MP4D_next_sync_sample(&m->mp4, m->vtrack, lo);
    for (int guard = 0; candidate >= 0 && guard < 64; guard++) {
        unsigned dts = 0;
        MP4D_sample_time(&m->mp4, m->vtrack, (unsigned)candidate, &dts, NULL);
        if (sample_pts(tr, (unsigned)candidate, dts) >= target) break;
        candidate = MP4D_next_sync_sample(&m->mp4, m->vtrack, (unsigned)candidate + 1);
    }

    if (candidate >= 0 && (unsigned)candidate < m->video_index) {
        /* The decoder is already beyond this GOP; do not seek backwards. */
        m->catchup_hold_until = position_ms + VIDEO_CATCHUP_HOLD_MS;
        return 0;
    }

    /* Queued copied frames are no longer useful after a seek. The currently
     * visible copy remains valid until a replacement is due. */
    for (int i = 0; i < m->qcount; i++) m->slots[m->queue[i]].used = 0;
    m->dropped += (unsigned)m->qcount;
    m->qcount = 0;
    m->sample_loaded = 0; m->sample_pos = m->sample_bytes = 0;
    edge264_flush(m->dec);
    if (candidate < 0) {
        /* There is no future random-access point. Do not spend seconds
         * decoding an obsolete final GOP after the media clock has passed. */
        if (m->video_index < tr->sample_count) m->dropped += tr->sample_count - m->video_index;
        m->video_index = tr->sample_count; m->video_eos = 2;
    } else {
        m->dropped += (unsigned)candidate - m->video_index;
        m->video_index = (unsigned)candidate; m->video_eos = 0;
        if (decoder_parameters(m)) return -1;
    }
    m->seeks++;
    m->catchup_hold_until = position_ms + VIDEO_CATCHUP_HOLD_MS;
    return 1;
}

static int present_due(browser_media_t *m, unsigned now_ms)
{
    int changed = 0;
    int64_t position = position_units(m, now_ms);
    while (m->qcount && m->slots[m->queue[0]].pts <= position) {
        int s = m->queue[0];
        for (int i = 1; i < m->qcount; i++) m->queue[i - 1] = m->queue[i];
        m->qcount--;
        /* If another frame is already due, this one cannot be visible even
         * for one Browser redraw. Count it as dropped, not as presented. */
        if (m->qcount && m->slots[m->queue[0]].pts <= position) {
            m->slots[s].used = 0; m->dropped++;
            continue;
        }
        if (m->current >= 0) m->slots[m->current].used = 0;
        m->current = s; m->presented++; changed = 1;
    }
    return changed;
}

/* --------------------------------------------------------------- audio -- */
static void audio_failed(browser_media_t *m, const char *message)
{
    if (m->audio_device && api->audio_close) api->audio_close();
    m->audio_device = 0;
    status(m, message);
}
static int audio_produce(browser_media_t *m)
{
    if (!m->aac_ready || m->audio_eos) return 0;
    if (AUDIO_RING_SHORTS - m->ar_count < 8192) return 0;
    MP4D_track_t *tr = &m->amp->track[m->atrack];
    const short *pcm = 0;
    unsigned produced = 0;
    int64_t offset = 0, dts = 0; unsigned bytes = 0, duration = 0;
    int as = audio_sample(m, &offset, &bytes, &dts, &duration);
    /* after a seek, skip (without decoding) to the new position */
    for (int skip = 0; as == 0 && m->audio_skip_until > 0 && skip < 4096; skip++) {
        if (dts + (int64_t)duration > m->audio_skip_until) { m->audio_skip_until = 0; break; }
        audio_advance(m);
        as = audio_sample(m, &offset, &bytes, &dts, &duration);
    }
    if (as == 2) return 2;
    if (as < 0) return -1;
    if (as == 0) {
        if (!bytes || bytes + 7 > m->aframe_cap || offset < 0 || (uint64_t)offset > m->ar->size ||
            bytes > m->ar->size - (size_t)offset)
            return -1;
        media_aac_adts(m->aframe, bytes, m->afreq, m->achannels);
        int read_result = read_mem(offset, m->aframe + 7, bytes, m->ar);
        if (read_result == 2) return 2;
        if (read_result) return -1;
        if (media_aac_decode(&m->aac, m->aframe, bytes + 7, &pcm, &produced)) return -1;
        audio_advance(m);
    } else {
        if (media_aac_flush(&m->aac, &pcm, &produced)) return -1;
        unsigned target = m->dash ? 0xffffffffu : tr->sample_count * 1024;
        if (m->audio_out_frames >= target) produced = 0;
        else if (produced / (2 * m->aac.channels) > target - m->audio_out_frames)
            produced = (target - m->audio_out_frames) * 2 * m->aac.channels;
        m->audio_eos = 1;
    }
    if (!m->aac.channels || produced % (2 * m->aac.channels)) return -1;
    if (m->audio_trim_pending && m->aac.rate && tr->timescale) {
        m->audio_trim_frames = (unsigned)((uint64_t)m->audio_trim_units * m->aac.rate / tr->timescale);
        m->audio_trim_pending = 0;
    }
    if (m->audio_trim_frames && produced) {
        unsigned frames = produced / (2 * m->aac.channels), drop = m->audio_trim_frames;
        if (drop > frames) drop = frames;
        pcm += drop * m->aac.channels;
        produced -= drop * 2 * m->aac.channels;
        m->audio_trim_frames -= drop;
        m->audio_out_frames += drop;
    }
    unsigned shorts = produced / 2;
    if (shorts > AUDIO_RING_SHORTS - m->ar_count) return -1;
    unsigned first = AUDIO_RING_SHORTS - m->ar_w;
    if (first > shorts) first = shorts;
    memcpy(m->aring + m->ar_w, pcm, first * 2);
    if (shorts > first) memcpy(m->aring, (const short *)pcm + first, (shorts - first) * 2);
    m->ar_w = (m->ar_w + shorts) % AUDIO_RING_SHORTS;
    m->ar_count += shorts;
    m->audio_out_frames += produced / (2 * m->aac.channels);
    return 1;
}

static int audio_prefetch_can_wait(browser_media_t *m)
{
    if (!api || api->version < 27 || !api->audio_buffered_ms ||
        !m->aac.channels || !m->aac.rate) return 0;
    int device_ms = api->audio_buffered_ms();
    if (device_ms < 0) device_ms = 0;
    uint64_t software_frames = m->ar_count / m->aac.channels;
    uint64_t headroom = software_frames * 1000u / m->aac.rate + (unsigned)device_ms;
    return headroom >= AUDIO_STARVATION_GUARD_MS;
}

static void audio_service(browser_media_t *m)
{
    if (!m->audio_device || m->paused) return;
    while (m->ar_count >= m->aac.channels) {
        unsigned contiguous = AUDIO_RING_SHORTS - m->ar_r;
        if (contiguous > m->ar_count) contiguous = m->ar_count;
        int frames = (int)(contiguous / m->aac.channels);
        short joined[4];
        const short *input = m->aring + m->ar_r;
        /* The resampler retains one boundary frame for interpolation. At the
         * circular-buffer wrap, one contiguous frame is therefore not enough:
         * join it to the first frame at the other end instead of spinning on
         * a write that can never accept input. */
        if (frames == 1 && m->ar_count >= 2 * m->aac.channels && m->aac.channels <= 2) {
            for (unsigned c = 0; c < m->aac.channels; c++) {
                joined[c] = m->aring[m->ar_r + c];
                joined[m->aac.channels + c] = m->aring[c];
            }
            input = joined; frames = 2;
        }
        int accepted = api->audio_write(input, frames);
        if (accepted < 0) { audio_failed(m, "Video playing; PCM audio device failed"); return; }
        if (!accepted) break;
        if (accepted > frames) { audio_failed(m, "Video playing; PCM audio driver error"); return; }
        unsigned advance = (unsigned)accepted * m->aac.channels;
        m->ar_r = (m->ar_r + advance) % AUDIO_RING_SHORTS;
        m->ar_count -= advance;
    }
    if (m->audio_eos && m->ar_count == m->aac.channels && m->aac.channels <= 2) {
        /* No next source frame exists at EOS. Repeat the final boundary once
         * so the interpolator can consume it without reading past the ring. */
        short last[4];
        for (unsigned c = 0; c < m->aac.channels; c++)
            last[c] = last[m->aac.channels + c] = m->aring[m->ar_r + c];
        int accepted = api->audio_write(last, 2);
        if (accepted != 1) { audio_failed(m, "Video playing; PCM audio final-frame error"); return; }
        m->ar_r = (m->ar_r + m->aac.channels) % AUDIO_RING_SHORTS;
        m->ar_count = 0;
    }
    if (m->audio_eos && !m->ar_count && !m->audio_flushed) {
        if (api->audio_write(NULL, 0) < 0) { audio_failed(m, "Video playing; PCM audio flush failed"); return; }
        m->audio_flushed = 1;
    }
    /* Refill in bounded batches. One 1024-sample AAC frame per UI pass is
     * not enough on a slow CPU when an H.264 frame or a scaled redraw takes
     * longer than 23 ms. Eight frames restore about 186 ms of headroom while
     * keeping every individual pass bounded. */
    for (int budget = 0; budget < 8 && !m->audio_eos &&
         AUDIO_RING_SHORTS - m->ar_count >= 8192; budget++) {
        int produced = audio_produce(m);
        if (produced == 2) {
            /* audio_service() runs before video_kick(), so clearing this
             * flag cannot hide a video-source miss later in the same pass. */
            if (audio_prefetch_can_wait(m)) m->ar->io_pending = 0;
            break;                       /* same AAC sample on the next pass */
        }
        if (produced < 0) {
            if (m->ar->io_failed) {
                m->failed = 1;
                audio_failed(m, "Video source failed; reload to try again");
            } else audio_failed(m, "Video playing; AAC audio decoding failed");
            return;
        }
    }
}
static int audio_init(browser_media_t *m)
{
    MP4D_track_t *tr = &m->amp->track[m->atrack];
    if ((!m->dash && tr->sample_count < 2) || media_aac_asc(tr->dsi, tr->dsi_bytes, &m->afreq, &m->achannels)) return -1;
    unsigned max_bytes = 0, first_bytes[2] = {0, 0};
    int64_t first_offset[2] = {0, 0};
    if (m->dash) {
        /* No global sample table: AAC frames are at most 768 bytes per
         * channel, so a fixed 16 KiB frame buffer is always enough. */
        max_bytes = 16384 - 7;
        for (int i = 0; i < 2; i++) {
            int64_t dts; unsigned dur;
            if (audio_sample(m, &first_offset[i], &first_bytes[i], &dts, &dur)) return -1;
            if (!first_bytes[i] || first_bytes[i] > max_bytes) return -1;
            frag_next(&m->af);
        }
        frag_seek(&m->af, 0);
    }
    for (unsigned i = 0; !m->dash && i < tr->sample_count; i++) {
        unsigned bytes, timestamp, duration;
        MP4D_file_offset_t offset = MP4D_frame_offset(&m->mp4, m->atrack, i, &bytes, &timestamp, &duration);
        if (!bytes || offset > m->ar->size || bytes > m->ar->size - offset) return -1;
        if (bytes > max_bytes) max_bytes = bytes;
        if (i < 2) { first_bytes[i] = bytes; first_offset[i] = offset; }
    }
    unsigned init_size = first_bytes[0] + first_bytes[1] + 14;
    unsigned char *init = malloc(init_size);
    if (!init) return -1;
    unsigned at = 0;
    for (unsigned i = 0; i < 2; i++) {
        media_aac_adts(init + at, first_bytes[i], m->afreq, m->achannels); at += 7;
        if (read_mem(first_offset[i], init + at, first_bytes[i], m->ar)) { free(init); return -1; }
        at += first_bytes[i];
    }
    int r = media_aac_init(&m->aac, init, init_size, 0);
    free(init);
    if (r) return -1;
    m->aac_ready = 1;
    m->aframe = malloc(max_bytes + 7);
    m->aring = malloc(AUDIO_RING_SHORTS * sizeof(short));
    m->aframe_cap = max_bytes + 7;
    if (!m->aframe || !m->aring) return -1;
    if (!api->audio_open || api->audio_open((int)m->aac.rate, (int)m->aac.channels) < 0) {
        status(m, "Video playing; no PCM audio device");
        return 0;
    }
    m->audio_device = 1;
    for (int i = 0; i < 64 && m->ar_count < AUDIO_RING_SHORTS / 2; i++)
        if (audio_produce(m) < 0) return -1;
    return 0;
}

/* --------------------------------------------------------------- public -- */
unsigned browser_media_position(browser_media_t *m, unsigned now_ms)
{
    if (!m) return 0;
    if (m->paused) return m->paused_ms;
    if (m->buffering) return m->buffering_ms;
    unsigned elapsed = now_ms - m->start_ms;
    /* A caller must use the same wrapping clock as open. Treat a value just
     * before start as zero rather than as nearly 49 days of playback. */
    if (elapsed > 0x7fffffffu) return 0;
    return elapsed > m->duration_ms ? m->duration_ms : elapsed;
}
unsigned browser_media_duration(browser_media_t *m) { return m ? m->duration_ms : 0; }
unsigned browser_media_presented(browser_media_t *m) { return m ? m->presented : 0; }
void browser_media_set_ready(browser_media_t *m, int (*ready)(void *token))
{
    if (m) m->ready = ready;
}
void browser_media_stats(browser_media_t *m, browser_media_stats_t *s)
{
    if (!s) return;
    memset(s, 0, sizeof *s);
    if (!m) return;
    s->presented = m->presented; s->dropped = m->dropped; s->seeks = m->seeks;
    s->buffer_events = m->buffer_events; s->queued = (unsigned)m->qcount;
    s->width = m->width; s->height = m->height; s->buffering = m->buffering;
    s->audio = m->audio_device;
    if (m->aac.channels && m->aac.rate)
        s->audio_ms = (unsigned)((uint64_t)(m->ar_count / m->aac.channels) * 1000u / m->aac.rate);
}
const char *browser_media_status(browser_media_t *m) { return m ? m->status : "No video"; }
int browser_media_audio(browser_media_t *m) { return m && m->audio_device; }
int browser_media_failed(browser_media_t *m) { return m && m->failed; }
int browser_media_finished(browser_media_t *m, unsigned now_ms)
{
    if (!m) return 1;
    if (m->failed) return 1;
    return m->video_eos == 2 && !m->qcount && browser_media_position(m, now_ms) >= m->duration_ms;
}
void browser_media_pause(browser_media_t *m, int paused, unsigned now_ms)
{
    if (!m || m->paused == paused) return;
    if (paused) m->paused_ms = browser_media_position(m, now_ms);
    else m->start_ms = now_ms - m->paused_ms;
    m->paused = paused;
    if (m->audio_device && api->audio_pause) api->audio_pause(paused || m->buffering);
    status(m, paused ? "Paused" : m->buffering ? "Buffering video; controls remain available" :
           (m->audio_device ? "Playing" : "Video playing; no PCM audio device"));
}
const unsigned char *browser_media_yuv(browser_media_t *m, int *width, int *height, int *bytes)
{
    if (!m || m->current < 0) return 0;
    if (width) *width = m->width;
    if (height) *height = m->height;
    if (bytes) *bytes = m->frame_bytes;
    return m->slots[m->current].yuv;
}

static browser_media_t *media_finish_open(browser_media_t *m, unsigned clock_start, unsigned now_ms,
                                          char *error, int error_max);
static browser_media_t *media_open_common(const void *data, browser_media_read_fn read,
                                          void *token, unsigned size, unsigned now_ms,
                                          char *error, int error_max)
{
    if (error && error_max) error[0] = 0;
    unsigned clock_start = api->ms ? api->ms() : now_ms;
    browser_media_t *m = calloc(1, sizeof(*m));
    if (!m) { copy_text(error, "Not enough memory for the media player", error_max); return 0; }
    m->current = -1; m->reader.data = data; m->reader.size = size;
    m->reader.read = read; m->reader.token = token; m->start_ms = now_ms;
    m->amp = &m->mp4; m->ar = &m->reader;
    if ((!data && !read) || size < 16 || !MP4D_open(&m->mp4, read_mem, &m->reader, size)) {
        /* A depth-zero allocation failure can leave partially populated
         * track tables even though MP4D_open reports failure.  The demuxer
         * was zero-initialised and its close is idempotent, so release that
         * partial state here as well as after a successful open. */
        MP4D_close(&m->mp4);
        copy_text(error, m->reader.io_failed ? "The video could not be buffered from the network" :
                         "The input is not a supported MP4 file", error_max);
        browser_media_close(m); return 0;
    }
    m->mp4_opened = 1;
    m->vtrack = m->mp4.track_count; m->atrack = m->mp4.track_count;
    for (unsigned i = 0; i < m->mp4.track_count; i++) {
        unsigned type = m->mp4.track[i].object_type_indication;
        if (type == MP4_OBJECT_TYPE_AVC && m->vtrack == m->mp4.track_count) m->vtrack = i;
        if ((type == 0x40 || (type >= 0x66 && type <= 0x68)) && m->atrack == m->mp4.track_count) {
            m->atrack = i; m->have_audio = 1;
        }
    }
    if (m->vtrack == m->mp4.track_count) {
        copy_text(error, "The MP4 has no supported H.264 video track", error_max);
        browser_media_close(m); return 0;
    }
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (!tr->sample_count || !tr->timescale) {
        copy_text(error, "The H.264 track has no playable samples", error_max);
        browser_media_close(m); return 0;
    }
    if (tr->edit_complex || tr->edit_delay_movie) {
        copy_text(error, "This MP4 uses an unsupported complex edit list", error_max);
        browser_media_close(m); return 0;
    }
    int64_t end = 0;
    for (unsigned i = 0; i < tr->sample_count; i++) {
        unsigned bytes, timestamp, duration;
        MP4D_frame_offset(&m->mp4, m->vtrack, i, &bytes, &timestamp, &duration);
        int64_t e = sample_pts(tr, i, timestamp) + duration;
        if (e > end) end = e;
    }
    m->duration_units = end; m->duration_ms = units_ms(m, end);
    if (m->have_audio) {
        MP4D_track_t *a = &m->mp4.track[m->atrack];
        if (a->edit_complex || a->edit_delay_movie || a->edit_media_time < 0) {
            copy_text(error, "This MP4 uses unsupported audio edit timing", error_max);
            browser_media_close(m); return 0;
        }
        /* Round 6: a simple edit list that starts the audio a little into
         * the track (ffmpeg and YouTube use it to hide the AAC encoder
         * priming, usually 1024 or 2112 samples): drop those PCM frames. */
        if (a->edit_media_time > 0 && a->timescale &&
            a->edit_media_time < (int64_t)a->timescale * 10) {
            m->audio_trim_units = a->edit_media_time;
            m->audio_trim_pending = 1;
        }
        if (a->timescale && a->duration_lo > (uint64_t)m->audio_trim_units) {
            unsigned ms = (unsigned)((uint64_t)(a->duration_lo - (unsigned)m->audio_trim_units) * 1000 / a->timescale);
            if (ms > m->duration_ms) m->duration_ms = ms;
        }
    }
    return media_finish_open(m, clock_start, now_ms, error, error_max);
}

static browser_media_t *media_finish_open(browser_media_t *m, unsigned clock_start, unsigned now_ms,
                                          char *error, int error_max)
{
    if (pico_simd_level() < 1) {
        copy_text(error, "Video playback needs a CPU with SSE2 (Pentium 4, Athlon 64 or newer)", error_max);
        browser_media_close(m); return 0;
    }
    m->dec = edge264_alloc(0, NULL, NULL, 0, NULL, NULL, NULL);
    if (!m->dec) {
        copy_text(error, "Not enough memory for the H.264 decoder", error_max);
        browser_media_close(m); return 0;
    }
    int r = decoder_parameters(m);
    if (r) {
        copy_text(error, "The H.264 sequence parameters could not be decoded", error_max);
        browser_media_close(m); return 0;
    }
    if (m->have_audio && audio_init(m)) {
        copy_text(error, m->reader.io_failed ? "The video could not be buffered from the network" :
                         "The AAC audio track could not be initialized", error_max);
        browser_media_close(m); return 0;
    }
    status(m, m->audio_device ? "Playing" : (m->have_audio ? "Video playing; no PCM audio device" : "Playing video without an audio track"));
    for (int i = 0; i < 64 && m->qcount < 4 && m->video_eos != 2; i++) {
        int kicked = video_kick(m);
        if (kicked < 0) {
            copy_text(error, m->reader.io_failed ? "The video could not be buffered from the network" :
                             "The H.264 video samples could not be decoded", error_max);
            browser_media_close(m); return 0;
        }
        if (kicked > 0) break;
    }
    present_due(m, 0);
    /* Demuxing, AAC setup and the initial video prefill can take substantial
     * time on a slow device. They are startup work, not elapsed playback. */
    unsigned clock_end = api->ms ? api->ms() : clock_start;
    m->start_ms = now_ms + (clock_end - clock_start);
    return m;
}

browser_media_t *browser_media_open(const void *data, unsigned size, unsigned now_ms,
                                    char *error, int error_max)
{
    return media_open_common(data, NULL, NULL, size, now_ms, error, error_max);
}

browser_media_t *browser_media_open_reader(browser_media_read_fn read, void *token,
                                           unsigned size, unsigned now_ms,
                                           char *error, int error_max)
{
    return media_open_common(NULL, read, token, size, now_ms, error, error_max);
}

/* Round 6: DASH open.  Each stream is a fragmented MP4 whose first
 * init_bytes (ftyp + moov + sidx; YouTube's indexRange end + 1) are read
 * synchronously; samples are then located lazily, fragment by fragment. */
static int dash_stream(browser_media_t *m, reader_t *rd, MP4D_demux_t *mp4, frag_track_t *ft,
                       unsigned init_bytes, const char *handler, int want_avc, unsigned *track)
{
    if (init_bytes < 32 || init_bytes > 1024 * 1024 || init_bytes > rd->size) return -1;
    unsigned char *init = malloc(init_bytes);
    if (!init) return -1;
    if (read_mem(0, init, init_bytes, rd)) { free(init); return -1; }
    int r = frag_init(ft, init, init_bytes, (uint32_t)rd->size, handler);
    free(init);
    if (r) return -1;
    if (!MP4D_open(mp4, read_mem, rd, init_bytes)) { MP4D_close(mp4); return -1; }
    *track = mp4->track_count;
    for (unsigned i = 0; i < mp4->track_count; i++) {
        unsigned type = mp4->track[i].object_type_indication;
        int ok = want_avc ? type == MP4_OBJECT_TYPE_AVC : (type == 0x40 || (type >= 0x66 && type <= 0x68));
        if (ok) { *track = i; break; }
    }
    return *track < mp4->track_count ? 0 : -1;
}

browser_media_t *browser_media_open_dash(browser_media_read_fn vread, void *vtoken, unsigned vsize, unsigned vinit,
                                         browser_media_read_fn aread, void *atoken, unsigned asize, unsigned ainit,
                                         unsigned now_ms, char *error, int error_max)
{
    if (error && error_max) error[0] = 0;
    unsigned clock_start = api->ms ? api->ms() : now_ms;
    browser_media_t *m = calloc(1, sizeof(*m));
    if (!m) { copy_text(error, "Not enough memory for the media player", error_max); return 0; }
    m->current = -1; m->dash = 1;
    m->reader.size = vsize; m->reader.read = vread; m->reader.token = vtoken;
    m->areader.size = asize; m->areader.read = aread; m->areader.token = atoken;
    m->amp = &m->amp4; m->ar = &m->areader; m->start_ms = now_ms;
    if (!vread || dash_stream(m, &m->reader, &m->mp4, &m->vf, vinit, "vide", 1, &m->vtrack)) {
        m->mp4_opened = 1;
        copy_text(error, m->reader.io_failed ? "The HD video stream could not be buffered" :
                         "The HD video stream is not a supported fragmented H.264 MP4", error_max);
        browser_media_close(m); return 0;
    }
    m->mp4_opened = 1;
    if (aread) {
        if (dash_stream(m, &m->areader, &m->amp4, &m->af, ainit, "soun", 0, &m->atrack)) {
            m->amp4_opened = 1;
            copy_text(error, m->areader.io_failed ? "The audio stream could not be buffered" :
                             "The audio stream is not a supported fragmented AAC MP4", error_max);
            browser_media_close(m); return 0;
        }
        m->amp4_opened = 1; m->have_audio = 1;
    }
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (!tr->timescale || tr->edit_complex || tr->edit_delay_movie || m->vf.timescale != tr->timescale) {
        copy_text(error, "This HD stream uses unsupported timing", error_max);
        browser_media_close(m); return 0;
    }
    m->dash_shift = tr->edit_media_time;
    if (!m->dash_shift) {
        /* No edit list (common in fragmented files): start at the first
         * frame's composition time so the first picture is at 0 ms. */
        frag_sample_t fs; int64_t dts;
        if (frag_peek(&m->vf, read_mem, &m->reader, &fs, &dts) == 0) m->dash_shift = dts + fs.cts;
    }
    m->duration_units = m->vf.total; m->duration_ms = units_ms(m, m->vf.total);
    if (m->have_audio && m->af.timescale) {
        unsigned ams = (unsigned)((uint64_t)m->af.total * 1000 / m->af.timescale);
        if (ams > m->duration_ms) m->duration_ms = ams;
    }
    return media_finish_open(m, clock_start, now_ms, error, error_max);
}

/* Jump to `ms`: video restarts at the sync sample at or before it, audio at
 * the same time; playback waits (buffering) until frames are ready. */
int browser_media_seek(browser_media_t *m, unsigned ms, unsigned now_ms)
{
    if (!m || m->failed || !m->dec) return -1;
    MP4D_track_t *tr = &m->mp4.track[m->vtrack];
    if (ms >= m->duration_ms) ms = m->duration_ms > 500 ? m->duration_ms - 500 : 0;
    int64_t target = position_units(m, ms), key = 0;
    if (m->dash) {
        int seg = frag_find(&m->vf, target + m->dash_shift, 0);
        if (seg < 0) seg = 0;
        frag_seek(&m->vf, seg);
        key = m->vf.nseg ? m->vf.seg[seg].time : 0;
    } else {
        int64_t wanted64 = target + tr->edit_media_time;
        unsigned wanted = wanted64 > 0 ? (wanted64 > 0xffffffffll ? 0xffffffffu : (unsigned)wanted64) : 0;
        unsigned lo = 0, hi = tr->sample_count;
        while (lo < hi) {
            unsigned mid = lo + (hi - lo) / 2, dts = 0;
            MP4D_sample_time(&m->mp4, m->vtrack, mid, &dts, NULL);
            if (dts <= wanted) lo = mid + 1; else hi = mid;
        }
        unsigned last = lo ? lo - 1 : 0;
        /* the last sync sample <= last (stss holds one-based numbers) */
        int best = (int)last;
        if (tr->sync_sample && tr->sync_sample_count) {
            unsigned a = 0, b = tr->sync_sample_count;
            while (a < b) {
                unsigned mid = a + (b - a) / 2;
                if (tr->sync_sample[mid] - 1 <= last) a = mid + 1; else b = mid;
            }
            best = a ? (int)tr->sync_sample[a - 1] - 1 : 0;
            if (best < 0) best = 0;
        }
        m->video_index = (unsigned)best;
        unsigned dts = 0;
        MP4D_sample_time(&m->mp4, m->vtrack, (unsigned)best, &dts, NULL);
        key = sample_pts(tr, (unsigned)best, dts);
    }
    if (key < 0) key = 0;
    unsigned pos = units_ms(m, key);
    for (int i = 0; i < m->qcount; i++) m->slots[m->queue[i]].used = 0;
    m->qcount = 0;
    m->sample_loaded = 0; m->sample_pos = m->sample_bytes = 0;
    edge264_flush(m->dec);
    m->video_eos = 0;
    if (decoder_parameters(m)) { m->failed = 1; status(m, "Video decoding failed after seeking"); return -1; }
    m->catchup_hold_until = pos + VIDEO_CATCHUP_HOLD_MS;

    if (m->have_audio && m->aac_ready) {
        MP4D_track_t *at = &m->amp->track[m->atrack];
        unsigned ats = m->dash ? m->af.timescale : at->timescale;
        int64_t atarget = ats ? (int64_t)pos * ats / 1000 : 0;
        if (!m->dash) atarget += m->audio_trim_units;   /* edit-list start */
        m->audio_trim_frames = 0; m->audio_trim_pending = 0;
        if (m->dash) {
            int seg = frag_find(&m->af, atarget, 0);
            frag_seek(&m->af, seg < 0 ? 0 : seg);
            m->audio_skip_until = atarget;
        } else {
            unsigned lo = 0, hi = at->sample_count;
            while (lo < hi) {
                unsigned mid = lo + (hi - lo) / 2, dts = 0;
                MP4D_sample_time(m->amp, m->atrack, mid, &dts, NULL);
                if ((int64_t)dts < atarget) lo = mid + 1; else hi = mid;
            }
            m->audio_index = lo; m->audio_skip_until = 0;
            m->audio_out_frames = lo * 1024;
        }
        m->ar_r = m->ar_w = m->ar_count = 0;
        m->audio_eos = 0; m->audio_flushed = 0;
        if (m->audio_device && api->audio_close && api->audio_open) {
            /* drop the PCM already queued in the sound card */
            api->audio_close();
            if (api->audio_open((int)m->aac.rate, (int)m->aac.channels) < 0) {
                m->audio_device = 0; status(m, "Video playing; no PCM audio device");
            }
        }
    }
    m->start_ms = now_ms - pos;
    m->paused_ms = pos;
    m->buffering = 1; m->buffering_ms = pos;
    m->buffering_wall = api->ms ? api->ms() : now_ms;
    if (m->audio_device && api->audio_pause) api->audio_pause(1);
    m->seeks++;
    status(m, "Seeking...");
    return 0;
}

/* Resume only after a real buffer has been rebuilt: the source reports at
 * least two chunks ahead (or EOF), and decoded frames are queued.  A safety
 * timeout guarantees that a misbehaving ready() can never wedge playback. */
#define MEDIA_RESUME_MAX_WAIT_MS 8000
static int media_can_resume(browser_media_t *m)
{
    if (m->video_eos != 2 && m->qcount < 3) return 0;
    if (!m->ready || (m->ready(m->reader.token) && (!m->dash || m->ready(m->areader.token)))) return 1;
    unsigned wall = api->ms ? api->ms() : 0;
    return wall - m->buffering_wall >= MEDIA_RESUME_MAX_WAIT_MS;
}
static void media_buffering(browser_media_t *m, unsigned now_ms, int pending)
{
    if (pending) {
        if (!m->buffering) {
            m->buffering_ms = browser_media_position(m, now_ms);
            m->buffering = 1;
            m->buffer_events++;
            m->buffering_wall = api->ms ? api->ms() : 0;
            if (m->audio_device && api->audio_pause) api->audio_pause(1);
            status(m, "Buffering video; controls remain available");
        }
    } else if (m->buffering && media_can_resume(m)) {
        /* Exclude only proven source starvation from the media clock.  A
         * slow decoder never takes this branch and still catches up by GOP. */
        m->start_ms = now_ms - m->buffering_ms;
        m->buffering = 0;
        if (m->audio_device && api->audio_pause) api->audio_pause(0);
        status(m, m->audio_device ? "Playing" :
               (m->have_audio ? "Video playing; no PCM audio device" : "Playing video without an audio track"));
    }
}

int browser_media_busy(browser_media_t *m)
{
    return m && !m->failed && !m->paused && m->cpu_wanted;
}

int browser_media_poll(browser_media_t *m, unsigned now_ms)
{
    if (m) m->cpu_wanted = 0;
    if (!m || m->failed || m->paused) return 0;
    int changed = 0;
    m->reader.io_pending = 0; m->ar->io_pending = 0;
    audio_service(m);
    if (m->failed) return 1;
    /* After audio_service(), io_pending means audible PCM is about to run
     * dry; the audio path already ignores misses it can absorb. */
    int audio_starved = m->ar->io_pending, video_wait = 0;
    m->reader.io_pending = 0; m->ar->io_pending = 0;
    /* Decode one sample per pass normally, but catch up with up to four when
     * the presentation queue is nearly empty (after a stall or a slow
     * repaint), so a short hiccup never turns into a run of late frames. */
    for (int kick = 0; kick < 4 && (m->qcount < 8 || m->video_eos); kick++) {
        if (kick && m->qcount >= 2) break;
        int kicked = video_kick(m);
        if (kicked < 0) {
            m->failed = 1;
            status(m, m->reader.io_failed ? "Video source failed; reload to try again" : "Video decoding failed");
            return 1;
        }
        if (kicked == 2) { video_wait = 1; break; }
        if (kicked) break;
        if (m->video_eos == 2) break;
    }
    if (drain_video(m)) { m->failed = 1; status(m, "Video output queue failed"); return 1; }
    m->cpu_wanted = !video_wait && m->qcount < 8 && m->video_eos != 2;

    /* A decode-ahead miss is not starvation while decoded frames remain:
     * only an empty queue (or starving audio) freezes the media clock. */
    int starving = audio_starved || (video_wait && !m->qcount);
    if (m->buffering && (video_wait || m->reader.io_pending)) starving = 1;
    media_buffering(m, now_ms, starving);
    if (!m->buffering) {
        unsigned position = browser_media_position(m, now_ms);
        changed |= present_due(m, position);
        if (catchup_seek(m, position) < 0) {
            m->failed = 1;
            status(m, "Video decoding failed while catching up");
            return 1;
        }
    }
    if (browser_media_finished(m, now_ms)) status(m, "Playback finished");
    return changed;
}

void browser_media_close(browser_media_t *m)
{
    if (!m) return;
    if (m->audio_device && api->audio_close) api->audio_close();
    if (m->aac_ready) media_aac_close(&m->aac);
    if (m->dec) edge264_free(&m->dec);
    if (m->mp4_opened) MP4D_close(&m->mp4);
    if (m->amp4_opened) MP4D_close(&m->amp4);
    frag_free(&m->vf); frag_free(&m->af);
    for (int i = 0; i < VIDEO_QUEUE; i++) free(m->slots[i].yuv);
    free(m->sample); free(m->aframe); free(m->aring); free(m);
}

/* Round 6 renderer: true colour, any source size up to 1080p.
 *
 *  - limited-range BT.601 YUV -> RGB through small lookup tables;
 *  - downscaling (or 1:1): every output pixel converts its own source
 *    pixel directly, so a 1080p frame shown 854 px wide converts only the
 *    pixels that are visible;
 *  - upscaling (e.g. 360p full screen): bilinear filtering.  Each source
 *    row is converted once, scaled horizontally once into a cached output
 *    row, and output rows blend two cached rows.  Interpolation works on
 *    packed 0x00RR00BB / 0x0000GG00 words, two multiplies per channel pair,
 *    so a 1920x1080 window costs a few milliseconds. */
#define MEDIA_CLAMP_OFF 384
static int media_tab_ys[256], media_tab_rv[256], media_tab_gu[256],
           media_tab_gv[256], media_tab_bu[256];
static unsigned char media_clamp8[1024];          /* x + OFF -> 0..255 */
static int media_tables_ready;

static void media_tables_init(void)
{
    if (media_tables_ready) return;
    for (int i = 0; i < 256; i++) {
        int luma = i - 16; if (luma < 0) luma = 0;
        media_tab_ys[i] = luma * 298 + 128;        /* +128: rounding */
        media_tab_rv[i] = 409 * (i - 128);
        media_tab_gu[i] = -100 * (i - 128);
        media_tab_gv[i] = -208 * (i - 128);
        media_tab_bu[i] = 516 * (i - 128);
    }
    for (int i = 0; i < 1024; i++) {
        int v = i - MEDIA_CLAMP_OFF;
        media_clamp8[i] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    media_tables_ready = 1;
}

static inline unsigned media_rgb(int yv, int u, int v)
{
    int ys = media_tab_ys[yv];
    unsigned r = media_clamp8[((ys + media_tab_rv[v]) >> 8) + MEDIA_CLAMP_OFF];
    unsigned g = media_clamp8[((ys + media_tab_gu[u] + media_tab_gv[v]) >> 8) + MEDIA_CLAMP_OFF];
    unsigned b = media_clamp8[((ys + media_tab_bu[u]) >> 8) + MEDIA_CLAMP_OFF];
    return r << 16 | g << 8 | b;
}

static void media_convert_row32(browser_media_t *m, const unsigned char *base, const unsigned char *up,
                                const unsigned char *vp, int sy, unsigned *out)
{
    const unsigned char *yp = base + sy * m->width;
    const unsigned char *ur = up + (sy >> 1) * m->cw;
    const unsigned char *vr = vp + (sy >> 1) * m->cw;
    int w = m->width, sx0 = 0;
    if (pico_simd_level() >= 1) sx0 = simd_yuv_row(yp, ur, vr, out, w);
    for (int sx = sx0; sx + 1 < w; sx += 2) {
        int u = ur[sx >> 1], v = vr[sx >> 1];
        int cr = media_tab_rv[v], cg = media_tab_gu[u] + media_tab_gv[v], cb = media_tab_bu[u];
        int y0 = media_tab_ys[yp[sx]], y1 = media_tab_ys[yp[sx + 1]];
        out[sx] = (unsigned)media_clamp8[((y0 + cr) >> 8) + MEDIA_CLAMP_OFF] << 16 |
                  (unsigned)media_clamp8[((y0 + cg) >> 8) + MEDIA_CLAMP_OFF] << 8 |
                  media_clamp8[((y0 + cb) >> 8) + MEDIA_CLAMP_OFF];
        out[sx + 1] = (unsigned)media_clamp8[((y1 + cr) >> 8) + MEDIA_CLAMP_OFF] << 16 |
                      (unsigned)media_clamp8[((y1 + cg) >> 8) + MEDIA_CLAMP_OFF] << 8 |
                      media_clamp8[((y1 + cb) >> 8) + MEDIA_CLAMP_OFF];
    }
    if (w & 1) out[w - 1] = media_rgb(yp[w - 1], ur[(w - 1) >> 1], vr[(w - 1) >> 1]);
}

static inline unsigned media_lerp(unsigned a, unsigned b, unsigned f)  /* f 0..256 */
{
    unsigned nf = 256 - f;
    unsigned rb = ((a & 0xff00ffu) * nf + (b & 0xff00ffu) * f) >> 8;
    unsigned g = ((a & 0x00ff00u) * nf + (b & 0x00ff00u) * f) >> 8;
    return (rb & 0xff00ffu) | (g & 0x00ff00u);
}

/* scratch buffers, grown on demand */
static unsigned *media_src[2], *media_hrow[2], *media_xmap;
static int media_src_cap, media_out_cap;
static int media_grow(int sw, int dw)
{
    if (sw + 2 > media_src_cap) {
        for (int i = 0; i < 2; i++) { free(media_src[i]); media_src[i] = malloc((size_t)(sw + 2) * 4); }
        media_src_cap = (media_src[0] && media_src[1]) ? sw + 2 : 0;
        if (!media_src_cap) return -1;
    }
    if (dw > media_out_cap) {
        for (int i = 0; i < 2; i++) { free(media_hrow[i]); media_hrow[i] = malloc((size_t)dw * 4); }
        free(media_xmap); media_xmap = malloc((size_t)dw * 4);
        media_out_cap = (media_hrow[0] && media_hrow[1] && media_xmap) ? dw : 0;
        if (!media_out_cap) return -1;
    }
    return 0;
}

static void media_black(unsigned int *fb, int fbw, int x, int y, int w, int h)
{
    for (int row = 0; row < h; row++) memset(fb + (y + row) * fbw + x, 0, (unsigned)w * 4);
}

void browser_media_render(browser_media_t *m, unsigned int *fb, int fbw,
                          int x, int y, int w, int h)
{
    if (!m || !fb || w <= 0 || h <= 0) return;
    if (m->current < 0 || !m->width || !m->height) { media_black(fb, fbw, x, y, w, h); return; }
    int dw = w, dh = (int)((long long)dw * m->height / m->width);
    if (dh > h) { dh = h; dw = (int)((long long)dh * m->width / m->height); }
    if (dw <= 0 || dh <= 0 || media_grow(m->width, dw)) { media_black(fb, fbw, x, y, w, h); return; }
    int dx = x + (w - dw) / 2, dy = y + (h - dh) / 2;
    media_tables_init();
    if (dy > y) media_black(fb, fbw, x, y, w, dy - y);
    if (dy + dh < y + h) media_black(fb, fbw, x, dy + dh, w, y + h - dy - dh);
    if (dx > x || dx + dw < x + w)
        for (int row = dy; row < dy + dh; row++) {
            if (dx > x) memset(fb + row * fbw + x, 0, (unsigned)(dx - x) * 4);
            if (dx + dw < x + w) memset(fb + row * fbw + dx + dw, 0, (unsigned)(x + w - dx - dw) * 4);
        }
    const unsigned char *base = m->slots[m->current].yuv;
    const unsigned char *up = base + m->width * m->height;
    const unsigned char *vp = up + m->cw * m->ch;
    int sw = m->width, sh = m->height;

    if (dw <= sw && dh <= sh) {
        /* nearest sample, converted per visible pixel */
        unsigned *xm = media_xmap;
        unsigned step = ((unsigned)sw << 16) / (unsigned)dw, pos = step >> 1;
        for (int xx = 0; xx < dw; xx++, pos += step) xm[xx] = pos >> 16;
        unsigned ystep = ((unsigned)sh << 16) / (unsigned)dh, ypos = ystep >> 1;
        for (int yy = 0; yy < dh; yy++, ypos += ystep) {
            int sy = (int)(ypos >> 16);
            const unsigned char *yp = base + sy * sw;
            const unsigned char *ur = up + (sy >> 1) * m->cw, *vr = vp + (sy >> 1) * m->cw;
            unsigned *out = fb + (dy + yy) * fbw + dx;
            if (dw == sw) media_convert_row32(m, base, up, vp, sy, out);
            else for (int xx = 0; xx < dw; xx++) {
                unsigned sx = xm[xx];
                out[xx] = media_rgb(yp[sx], ur[sx >> 1], vr[sx >> 1]);
            }
        }
        return;
    }

    /* bilinear upscale: source position of output pixel centres, 8.8 fixed */
    unsigned *xm = media_xmap;   /* index << 8 | weight */
    for (int xx = 0; xx < dw; xx++) {
        int fx = (int)(((2LL * xx + 1) * sw * 256 / (2LL * dw)) - 128);
        if (fx < 0) fx = 0;
        int ix = fx >> 8, f = fx & 255;
        if (ix >= sw - 1) { ix = sw - 1; f = 0; }
        xm[xx] = (unsigned)ix << 8 | (unsigned)f;
    }
    int cached[2] = { -1, -1 };          /* source row held by hrow[i] */
    int simd = pico_simd_level() >= 1;
    for (int yy = 0; yy < dh; yy++) {
        int fy = (int)(((2LL * yy + 1) * sh * 256 / (2LL * dh)) - 128);
        if (fy < 0) fy = 0;
        int iy = fy >> 8, f = fy & 255;
        if (iy >= sh - 1) { iy = sh - 1; f = 0; }
        int need[2] = { iy, iy + 1 < sh ? iy + 1 : iy };
        if (cached[1] == need[0] && cached[0] != need[0]) {
            /* moved down one source row: the old second row becomes first */
            unsigned *t = media_hrow[0]; media_hrow[0] = media_hrow[1]; media_hrow[1] = t;
            cached[0] = cached[1]; cached[1] = -1;
        }
        for (int k = 0; k < 2; k++) {
            if (cached[k] == need[k]) continue;
            unsigned *src = media_src[0];
            media_convert_row32(m, base, up, vp, need[k], src);
            src[sw] = src[sw - 1];
            unsigned *hr = media_hrow[k];
            if (simd) simd_hscale(src, hr, xm, dw);
            else for (int xx = 0; xx < dw; xx++) {
                unsigned e = xm[xx], ix = e >> 8, wf = e & 255;
                hr[xx] = wf ? media_lerp(src[ix], src[ix + 1], wf) : src[ix];
            }
            cached[k] = need[k];
        }
        unsigned *rows[2] = { media_hrow[0], media_hrow[1] };
        unsigned *out = fb + (dy + yy) * fbw + dx;
        if (!f || need[0] == need[1]) memcpy(out, rows[0], (size_t)dw * 4);
        else if (simd) simd_vlerp(out, rows[0], rows[1], (unsigned)f, dw);
        else for (int xx = 0; xx < dw; xx++) out[xx] = media_lerp(rows[0][xx], rows[1][xx], (unsigned)f);
    }
}
