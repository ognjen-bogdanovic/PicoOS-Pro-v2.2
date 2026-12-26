#ifndef PICO_BROWSER_MEDIA_H
#define PICO_BROWSER_MEDIA_H

#include <stddef.h>

typedef struct browser_media browser_media_t;

/* The input MP4 remains owned by the caller and must outlive the player. */
browser_media_t *browser_media_open(const void *data, unsigned size, unsigned now_ms,
                                    char *error, int error_max);
/* Absolute-offset reader for bounded network/range caching. It must fill the
 * entire requested span or return nonzero. No source data is retained by the
 * demuxer after its read callback returns. */
typedef int (*browser_media_read_fn)(long long offset, void *buffer, size_t size, void *token);
browser_media_t *browser_media_open_reader(browser_media_read_fn read, void *token,
                                           unsigned size, unsigned now_ms,
                                           char *error, int error_max);
/* Round 6: DASH playback (separate fragmented video and audio MP4 streams,
 * e.g. YouTube 720p/1080p).  *_init is the byte length of each init
 * segment including its sidx.  aread may be NULL for silent video. */
browser_media_t *browser_media_open_dash(browser_media_read_fn vread, void *vtoken, unsigned vsize, unsigned vinit,
                                         browser_media_read_fn aread, void *atoken, unsigned asize, unsigned ainit,
                                         unsigned now_ms, char *error, int error_max);
/* Jump to a position (milliseconds).  0 on success. */
int browser_media_seek(browser_media_t *m, unsigned ms, unsigned now_ms);
void browser_media_close(browser_media_t *m);
/* One bounded decode/step call. Nonzero means that a repaint is useful. */
int browser_media_poll(browser_media_t *m, unsigned now_ms);
/* 1 when the last poll left decode work that needs only CPU (the queue is
 * not full and no network read is pending): the caller should not sleep. */
int browser_media_busy(browser_media_t *m);
void browser_media_render(browser_media_t *m, unsigned int *fb, int fbw,
                          int x, int y, int w, int h);
void browser_media_pause(browser_media_t *m, int paused, unsigned now_ms);
unsigned browser_media_position(browser_media_t *m, unsigned now_ms);
unsigned browser_media_duration(browser_media_t *m);
unsigned browser_media_presented(browser_media_t *m);
/* Optional source readiness test (e.g. browser_range_ready).  After a stall
 * playback resumes only when it returns nonzero, so one network hiccup gives
 * one short pause instead of a burst of stutters. */
void browser_media_set_ready(browser_media_t *m, int (*ready)(void *token));
typedef struct {
    unsigned presented, dropped, seeks, buffer_events, queued, audio_ms;
    int width, height, buffering, audio;
} browser_media_stats_t;
void browser_media_stats(browser_media_t *m, browser_media_stats_t *s);
const char *browser_media_status(browser_media_t *m);
int browser_media_finished(browser_media_t *m, unsigned now_ms);
int browser_media_audio(browser_media_t *m);
/* 1 after a fatal source or decoder error (the player has stopped). */
int browser_media_failed(browser_media_t *m);
/* Current presented frame, for validation and alternative renderers. */
const unsigned char *browser_media_yuv(browser_media_t *m,
                                       int *width, int *height, int *bytes);

#endif
