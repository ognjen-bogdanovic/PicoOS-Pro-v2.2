/* Actual-object freestanding i386 AAC-LC test, using the public libxaac API. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ixheaac_type_def.h"
#include "ixheaac_error_standards.h"
#include "ixheaacd_error_handler.h"
#include "ixheaacd_apicmd_standards.h"
#include "ixheaacd_memory_standards.h"
#include "ixheaacd_aac_config.h"

extern IA_ERRORCODE ixheaacd_dec_api(pVOID obj, WORD32 cmd, WORD32 idx, pVOID value);
extern const unsigned char test_adts[], test_crc32[];
extern const unsigned int test_adts_size, test_crc32_size;

typedef struct {
    void *handle, *memtabs, *mem[4];
    unsigned char *input, *output;
    unsigned input_size;
} Codec;

static int call(Codec *c, WORD32 cmd, WORD32 idx, void *value, const char *what)
{
    IA_ERRORCODE e = ixheaacd_dec_api(c->handle, cmd, idx, value);
    if (e != IA_NO_ERROR) printf("AAC %s error %d\n", what, (int)e);
    return e;
}
static void *alloc_aligned(unsigned size, unsigned alignment)
{
    if (alignment < sizeof(void *)) alignment = sizeof(void *);
    if (alignment & (alignment - 1)) return NULL;
    size_t bytes = (size + alignment - 1) & ~(size_t)(alignment - 1);
    return aligned_alloc(alignment, bytes ? bytes : alignment);
}
static int codec_init(Codec *c)
{
    memset(c, 0, sizeof(*c));
    UWORD32 size = 0;
    if (ixheaacd_dec_api(NULL, IA_API_CMD_GET_API_SIZE, 0, &size) || !size) return 1;
    c->handle = malloc(size);
    if (!c->handle) return 1;
    if (call(c, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_API_PRE_CONFIG_PARAMS, NULL, "preconfig")) return 1;
    UWORD32 mp4 = 0, pcm = 16, downmix = 0, stereo = 1, maxch = 2;
    if (call(c, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_ISMP4, &mp4, "mp4") ||
        call(c, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_PCM_WDSZ, &pcm, "pcm") ||
        call(c, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_DOWNMIX, &downmix, "downmix") ||
        call(c, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_TOSTEREO, &stereo, "stereo") ||
        call(c, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_MAX_CHANNEL, &maxch, "maxch")) return 1;
    if (call(c, IA_API_CMD_GET_MEMTABS_SIZE, 0, &size, "memtabs size")) return 1;
    c->memtabs = malloc(size);
    if (!c->memtabs) return 1;
    if (call(c, IA_API_CMD_SET_MEMTABS_PTR, 0, c->memtabs, "memtabs ptr") ||
        call(c, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_API_POST_CONFIG_PARAMS, NULL, "postconfig")) return 1;
    for (int i = 0; i < 4; i++) {
        WORD32 bytes = 0, alignment = 0, type = 0;
        if (call(c, IA_API_CMD_GET_MEM_INFO_SIZE, i, &bytes, "mem size") ||
            call(c, IA_API_CMD_GET_MEM_INFO_ALIGNMENT, i, &alignment, "mem alignment") ||
            call(c, IA_API_CMD_GET_MEM_INFO_TYPE, i, &type, "mem type")) return 1;
        c->mem[i] = alloc_aligned((unsigned)bytes, (unsigned)alignment);
        if (!c->mem[i]) { printf("AAC memory %d allocation failed (%d bytes)\n", i, (int)bytes); return 1; }
        if (call(c, IA_API_CMD_SET_MEM_PTR, i, c->mem[i], "mem ptr")) return 1;
        if (type == IA_MEMTYPE_INPUT) { c->input = c->mem[i]; c->input_size = (unsigned)bytes; }
        if (type == IA_MEMTYPE_OUTPUT) c->output = c->mem[i];
    }
    return !c->input || !c->output;
}
static void codec_free(Codec *c)
{
    for (int i = 0; i < 4; i++) free(c->mem[i]);
    free(c->memtabs); free(c->handle);
}
static int emit(Codec *c, unsigned char *pcm, unsigned *used, unsigned capacity, unsigned bytes)
{
    if (bytes > capacity - *used) return 1;
    memcpy(pcm + *used, c->output, bytes);
    *used += bytes;
    return 0;
}
static int decode_frame(Codec *c, const unsigned char *frame, unsigned bytes, int initialize,
                        unsigned char *pcm, unsigned *used, unsigned capacity,
                        unsigned *rate, unsigned *channels)
{
    if (!bytes || bytes > c->input_size) return 1;
    memcpy(c->input, frame, bytes);
    UWORD32 input_bytes = bytes;
    if (call(c, IA_API_CMD_SET_INPUT_BYTES, 0, &input_bytes, "input bytes")) return 1;
    if (initialize) {
        UWORD32 done = 0; WORD32 consumed = 0;
        for (int attempt = 0; attempt < 8 && !done; attempt++) {
            input_bytes = bytes;
            if (call(c, IA_API_CMD_SET_INPUT_BYTES, 0, &input_bytes, "init input") ||
                call(c, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_PROCESS, NULL, "init process") ||
                call(c, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_DONE_QUERY, &done, "init done") ||
                call(c, IA_API_CMD_GET_CURIDX_INPUT_BUF, 0, &consumed, "init consumed")) return 1;
        }
        if (!done) return 1;
        WORD32 r = 0, ch = 0, width = 0;
        if (call(c, IA_API_CMD_GET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_SAMP_FREQ, &r, "rate") ||
            call(c, IA_API_CMD_GET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_NUM_CHANNELS, &ch, "channels") ||
            call(c, IA_API_CMD_GET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_PCM_WDSZ, &width, "pcm query")) return 1;
        if (width != 16 || r <= 0 || ch <= 0 || ch > 2) return 1;
        *rate = (unsigned)r; *channels = (unsigned)ch;
        memcpy(c->input, frame, bytes);
        if (call(c, IA_API_CMD_SET_INPUT_BYTES, 0, &input_bytes, "first input")) return 1;
    }
    if (call(c, IA_API_CMD_EXECUTE, IA_CMD_TYPE_DO_EXECUTE, NULL, "execute")) return 1;
    WORD32 output_bytes = 0, consumed = 0;
    if (call(c, IA_API_CMD_GET_OUTPUT_BYTES, 0, &output_bytes, "output bytes") ||
        call(c, IA_API_CMD_GET_CURIDX_INPUT_BUF, 0, &consumed, "consumed")) return 1;
    if (output_bytes < 0 || emit(c, pcm, used, capacity, (unsigned)output_bytes)) return 1;
    return 0;
}
static unsigned crc32_bytes(const unsigned char *p, unsigned n)
{
    unsigned crc = 0xffffffffu;
    for (unsigned i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xedb88320u & (unsigned)-(int)(crc & 1));
    }
    return ~crc;
}
static int parse_adts(unsigned pos, unsigned *bytes)
{
    const unsigned char *h = test_adts + pos;
    if (pos + 7 > test_adts_size || h[0] != 0xff || (h[1] & 0xf6) != 0xf0) return 1;
    unsigned header = (h[1] & 1) ? 7 : 9;
    *bytes = ((unsigned)(h[3] & 3) << 11) | ((unsigned)h[4] << 3) | (h[5] >> 5);
    return *bytes < header || *bytes > test_adts_size - pos;
}
int main(void)
{
    unsigned expected_frames = test_crc32_size / 4;
    unsigned capacity = expected_frames * 4096;
    unsigned char *pcm = malloc(capacity);
    Codec c;
    unsigned pos = 0, frames = 0, used = 0, rate = 0, channels = 0;
    int failed = 0, errors = 0;
    if (!pcm || test_crc32_size != expected_frames * 4 || codec_init(&c)) return 2;
    while (pos < test_adts_size) {
        unsigned bytes = 0;
        if (parse_adts(pos, &bytes)) return 2;
        pos += bytes; frames++;
    }
    if (frames != expected_frames) { printf("AAC frame count %u != %u\n", frames, expected_frames); return 2; }
    pos = 0; frames = 0;
    while (pos < test_adts_size && !failed) {
        unsigned bytes = 0;
        if (parse_adts(pos, &bytes)) { failed = 1; break; }
        unsigned supplied = frames == 0 ? (test_adts_size < c.input_size ? test_adts_size : c.input_size) : bytes;
        failed = decode_frame(&c, test_adts + pos, supplied, frames == 0,
                              pcm, &used, capacity, &rate, &channels);
        frames++; pos += bytes;
    }
    if (!failed) {
        WORD32 output_bytes = 0;
        failed = call(&c, IA_API_CMD_INPUT_OVER, 0, NULL, "input over") ||
                 call(&c, IA_API_CMD_EXECUTE, IA_CMD_TYPE_DO_EXECUTE, NULL, "flush execute") ||
                 call(&c, IA_API_CMD_GET_OUTPUT_BYTES, 0, &output_bytes, "flush output");
        if (output_bytes < 0) failed = 1;
        if (!failed && (unsigned)output_bytes > capacity - used) output_bytes = (WORD32)(capacity - used);
        if (!failed && output_bytes && emit(&c, pcm, &used, capacity, (unsigned)output_bytes)) failed = 1;
    }
    if (rate != 44100 || channels != 2 || used != capacity) failed = 1;
    for (unsigned i = 0; i < expected_frames && !failed; i++) {
        unsigned expected = (unsigned)test_crc32[i * 4] |
                            ((unsigned)test_crc32[i * 4 + 1] << 8) |
                            ((unsigned)test_crc32[i * 4 + 2] << 16) |
                            ((unsigned)test_crc32[i * 4 + 3] << 24);
        if (crc32_bytes(pcm + i * 4096, 4096) != expected) {
            if (errors < 8) printf("AAC CRC mismatch frame %u\n", i);
            errors++;
        }
    }
    printf("I386_AUDIO frames=%u rate=%u channels=%u bytes=%u crc-errors=%d status=%s\n",
           frames, rate, channels, used, errors, !failed && !errors ? "PASS" : "FAIL");
    codec_free(&c); free(pcm);
    return failed || errors;
}
