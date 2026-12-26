/* libxaac public-API adapter shared by media tests and the PicoOS Browser. */
#include <stdlib.h>
#include <string.h>
#include "media_aac.h"
#include "ixheaac_type_def.h"
#include "ixheaac_error_standards.h"
#include "ixheaacd_error_handler.h"
#include "ixheaacd_apicmd_standards.h"
#include "ixheaacd_memory_standards.h"
#include "ixheaacd_aac_config.h"

extern IA_ERRORCODE ixheaacd_dec_api(pVOID obj, WORD32 cmd, WORD32 idx, pVOID value);

int media_aac_asc(const unsigned char *asc, unsigned bytes,
                  unsigned *frequency_index, unsigned *channel_config)
{
    if (!asc || bytes < 2) return -1;
    unsigned aot = asc[0] >> 3;
    if (aot == 31 || aot != 2) return -1; /* YouTube progressive uses AAC-LC. */
    unsigned freq = ((asc[0] & 7) << 1) | (asc[1] >> 7);
    unsigned channels = (asc[1] >> 3) & 15;
    if (freq > 12 || channels < 1 || channels > 2) return -1;
    *frequency_index = freq; *channel_config = channels;
    return 0;
}
void media_aac_adts(unsigned char h[7], unsigned raw_bytes,
                    unsigned frequency_index, unsigned channel_config)
{
    unsigned length = raw_bytes + 7;
    h[0] = 0xff; h[1] = 0xf1;             /* MPEG-4, no CRC, AAC-LC. */
    h[2] = (unsigned char)(0x40 | (frequency_index << 2) | (channel_config >> 2));
    h[3] = (unsigned char)(((channel_config & 3) << 6) | (length >> 11));
    h[4] = (unsigned char)(length >> 3);
    h[5] = (unsigned char)(((length & 7) << 5) | 0x1f);
    h[6] = 0xfc;
}

static int call(media_aac_t *a, WORD32 cmd, WORD32 idx, void *value)
{
    IA_ERRORCODE e = ixheaacd_dec_api(a->handle, cmd, idx, value);
    if (e != IA_NO_ERROR) a->last_error = (int)e;
    return e == IA_NO_ERROR ? 0 : -1;
}
static void *alloc_aligned(unsigned size, unsigned alignment)
{
    if (alignment < sizeof(void *)) alignment = sizeof(void *);
    if (alignment & (alignment - 1)) return NULL;
    size_t bytes = (size + alignment - 1) & ~(size_t)(alignment - 1);
    return aligned_alloc(alignment, bytes ? bytes : alignment);
}
void media_aac_close(media_aac_t *a)
{
    if (!a) return;
    /* alloc_aligned() returns a shifted pointer whose original allocation
     * is stored immediately before it.  Plain free() on that pointer is an
     * invalid free and used to corrupt the heap on every media close. */
    for (int i = 0; i < 4; i++) aligned_free(a->mem[i]);
    free(a->memtabs); free(a->handle);
    memset(a, 0, sizeof(*a));
}
static int aac_init_partial(media_aac_t *a, const unsigned char *config, unsigned bytes, int raw_mp4)
{
    memset(a, 0, sizeof(*a));
    if (!config || !bytes) return -1;
    UWORD32 size = 0;
    if (ixheaacd_dec_api(NULL, IA_API_CMD_GET_API_SIZE, 0, &size) || !size) return -1;
    a->handle = malloc(size);
    if (!a->handle) return -1;
    if (call(a, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_API_PRE_CONFIG_PARAMS, NULL)) return -1;
    UWORD32 mp4 = raw_mp4 ? 1u : 0u, pcm = 16, downmix = 0, stereo = 1, maxch = 2;
    if (call(a, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_ISMP4, &mp4) ||
        call(a, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_PCM_WDSZ, &pcm) ||
        call(a, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_DOWNMIX, &downmix) ||
        call(a, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_TOSTEREO, &stereo) ||
        call(a, IA_API_CMD_SET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_MAX_CHANNEL, &maxch)) return -1;
    if (call(a, IA_API_CMD_GET_MEMTABS_SIZE, 0, &size)) return -1;
    a->memtabs = malloc(size);
    if (!a->memtabs) return -1;
    if (call(a, IA_API_CMD_SET_MEMTABS_PTR, 0, a->memtabs) ||
        call(a, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_API_POST_CONFIG_PARAMS, NULL)) return -1;
    for (int i = 0; i < 4; i++) {
        WORD32 amount = 0, alignment = 0, type = 0;
        if (call(a, IA_API_CMD_GET_MEM_INFO_SIZE, i, &amount) ||
            call(a, IA_API_CMD_GET_MEM_INFO_ALIGNMENT, i, &alignment) ||
            call(a, IA_API_CMD_GET_MEM_INFO_TYPE, i, &type)) return -1;
        if (amount < 0) return -1;
        a->mem[i] = alloc_aligned((unsigned)amount, (unsigned)alignment);
        if (!a->mem[i]) return -1;
        if (call(a, IA_API_CMD_SET_MEM_PTR, i, a->mem[i])) return -1;
        if (type == IA_MEMTYPE_INPUT) { a->input = a->mem[i]; a->input_size = (unsigned)amount; }
        if (type == IA_MEMTYPE_OUTPUT) a->output = a->mem[i];
    }
    if (!a->input || !a->output || bytes > a->input_size) return -1;
    UWORD32 done = 0;
    for (int attempt = 0; attempt < 8 && !done; attempt++) {
        WORD32 consumed = 0;
        UWORD32 input_bytes = bytes;
        memcpy(a->input, config, bytes);
        if (call(a, IA_API_CMD_SET_INPUT_BYTES, 0, &input_bytes) ||
            call(a, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_PROCESS, NULL) ||
            call(a, IA_API_CMD_INIT, IA_CMD_TYPE_INIT_DONE_QUERY, &done) ||
            call(a, IA_API_CMD_GET_CURIDX_INPUT_BUF, 0, &consumed)) return -1;
    }
    if (!done) return -1;
    WORD32 rate = 0, channels = 0, width = 0;
    if (call(a, IA_API_CMD_GET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_SAMP_FREQ, &rate) ||
        call(a, IA_API_CMD_GET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_NUM_CHANNELS, &channels) ||
        call(a, IA_API_CMD_GET_CONFIG_PARAM, IA_ENHAACPLUS_DEC_CONFIG_PARAM_PCM_WDSZ, &width)) return -1;
    if (width != 16 || rate <= 0 || channels <= 0 || channels > 2) return -1;
    a->rate = (unsigned)rate; a->channels = (unsigned)channels;
    return 0;
}
int media_aac_init(media_aac_t *a, const unsigned char *config, unsigned bytes, int raw_mp4)
{
    int r = aac_init_partial(a, config, bytes, raw_mp4);
    /* Every allocation belongs to this initializer, including when a later
     * decoder configuration or OOM step fails.  Do not leave a large handle
     * behind merely because the caller never marks AAC as ready. */
    if (r) media_aac_close(a);
    return r;
}
int media_aac_decode(media_aac_t *a, const unsigned char *frame, unsigned bytes,
                     const short **out, unsigned *out_bytes)
{
    *out = NULL; *out_bytes = 0;
    if (!frame || !bytes || bytes > a->input_size) return -1;
    memcpy(a->input, frame, bytes);
    UWORD32 input_bytes = bytes;
    WORD32 produced = 0, consumed = 0;
    if (call(a, IA_API_CMD_SET_INPUT_BYTES, 0, &input_bytes) ||
        call(a, IA_API_CMD_EXECUTE, IA_CMD_TYPE_DO_EXECUTE, NULL) ||
        call(a, IA_API_CMD_GET_OUTPUT_BYTES, 0, &produced) ||
        call(a, IA_API_CMD_GET_CURIDX_INPUT_BUF, 0, &consumed)) return -1;
    if (produced < 0) return -1;
    *out = (const short *)a->output; *out_bytes = (unsigned)produced;
    return 0;
}
int media_aac_flush(media_aac_t *a, const short **out, unsigned *out_bytes)
{
    *out = NULL; *out_bytes = 0;
    WORD32 produced = 0;
    UWORD32 input_bytes = 0;
    if (call(a, IA_API_CMD_SET_INPUT_BYTES, 0, &input_bytes) ||
        call(a, IA_API_CMD_INPUT_OVER, 0, NULL) ||
        call(a, IA_API_CMD_EXECUTE, IA_CMD_TYPE_DO_EXECUTE, NULL) ||
        call(a, IA_API_CMD_GET_OUTPUT_BYTES, 0, &produced)) return -1;
    if (produced < 0) return -1;
    *out = (const short *)a->output; *out_bytes = (unsigned)produced;
    return 0;
}
