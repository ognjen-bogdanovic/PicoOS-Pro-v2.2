/* clip.c -- the clipboard (api v33)
 *
 * One clipboard for the whole machine, so Ctrl+C in one program and
 * Ctrl+V in another work the way people expect: copy a link in the
 * browser, paste it into the Download Manager; copy a file in one File
 * Explorer window, paste it in another.
 *
 * It holds one item:
 *   CLIP_TEXT  plain text (a link, a line, a whole note)
 *   CLIP_FILE  a file or folder: "c" or "x" (copy / cut), "f" or "d"
 *              (file / folder), then the full path.  Text fields that ask
 *              for text get the path, so a copied file pastes as its name.
 * The buffer lives on the heap (the low kernel has no room for it) and is
 * allocated on first use.
 */
#include "pico.h"

#define CLIP_MAX 16384

static char *clip_buf;
static int   clip_len, clip_kind;

int clip_set(int type, const char *data, int len)
{
    if (type <= 0 || !data || len <= 0) {
        u32 f = irq_save(); clip_len = 0; clip_kind = 0; irq_restore(f);
        return 0;
    }
    if (len > CLIP_MAX - 1) len = CLIP_MAX - 1;
    if (!clip_buf) {
        clip_buf = (char *)kmalloc(CLIP_MAX);
        if (!clip_buf) return -1;
    }
    u32 f = irq_save();
    memcpy(clip_buf, data, (size_t)len);
    clip_buf[len] = 0;
    clip_len = len;
    clip_kind = type;
    irq_restore(f);
    return len;
}

/* Copies the item into buf (always 0-terminated) and returns its length,
 * or -1 when the clipboard is empty.  *type gets the kind of item. */
int clip_get(int *type, char *buf, int max)
{
    if (type) *type = clip_kind;
    if (!clip_kind || !clip_buf) { if (buf && max > 0) buf[0] = 0; return -1; }
    if (!buf || max <= 0) return clip_len;
    u32 f = irq_save();
    int n = clip_len < max - 1 ? clip_len : max - 1;
    memcpy(buf, clip_buf, (size_t)n);
    buf[n] = 0;
    irq_restore(f);
    return n;
}

/* The clipboard as text: a copied file gives its path. */
int clip_text(char *buf, int max)
{
    int t = 0;
    int n = clip_get(&t, buf, max);
    if (n < 0) return -1;
    if (t == CLIP_FILE && n >= 2) {
        for (int i = 2; i <= n; i++) buf[i - 2] = buf[i];
        n -= 2;
    }
    return n;
}
