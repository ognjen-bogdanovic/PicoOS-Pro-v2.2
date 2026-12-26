#ifndef PICO_MEDIA_AAC_H
#define PICO_MEDIA_AAC_H

typedef struct {
    void *handle, *memtabs, *mem[4];
    unsigned char *input, *output;
    unsigned input_size;
    unsigned rate, channels;
    int last_error;
} media_aac_t;

/* Parse the AAC-LC fields needed to repackage MP4 raw samples as ADTS. */
int media_aac_asc(const unsigned char *asc, unsigned bytes,
                  unsigned *frequency_index, unsigned *channel_config);
void media_aac_adts(unsigned char header[7], unsigned raw_bytes,
                    unsigned frequency_index, unsigned channel_config);

/* raw_mp4=0: ADTS data for stream detection. raw_mp4=1: MP4 esds ASC. */
int media_aac_init(media_aac_t *a, const unsigned char *config, unsigned bytes, int raw_mp4);
/* Returns 0, sets *out to decoder-owned PCM valid until the next call. */
int media_aac_decode(media_aac_t *a, const unsigned char *frame, unsigned bytes,
                     const short **out, unsigned *out_bytes);
int media_aac_flush(media_aac_t *a, const short **out, unsigned *out_bytes);
void media_aac_close(media_aac_t *a);

#endif
