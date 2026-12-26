/* Bounded ordinary Browser downloads, deliberately separate from PKI. */
#include "picoapp.h"
#include "browser_download.h"
#include <string.h>

static int safe_char(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == ' ';
}
static void copy_string(char *out, int max, const char *in)
{
    if (!out || max <= 0) return;
    int n = 0; if (in) while (in[n] && n < max - 1) { out[n] = in[n]; n++; }
    out[n] = 0;
}
static void append_string(char *out, int max, const char *in)
{
    int n = (int)strlen(out); if (n >= max - 1) return;
    copy_string(out + n, max - n, in);
}
static void append_number(char *out, int max, int value)
{
    char tmp[16]; int n = 0, start;
    if (!value) tmp[n++] = '0';
    while (value && n < 15) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    start = (int)strlen(out);
    while (n && start < max - 1) out[start++] = tmp[--n];
    out[start] = 0;
}

void browser_download_basename(const char *source, char *out, int max)
{
    if (!out || max <= 0) return;
    if (max > 32) max = 32;              /* PicoOS filenames are 31 chars + NUL */
    out[0] = 0;
    if (!source) { copy_string(out, max, "download.bin"); return; }
    const char *start = source, *p = source;
    while (*p && *p != '?' && *p != '#') { if (*p == '/' || *p == '\\' || *p == ':') start = p + 1; p++; }
    char clean[128]; int n = 0;
    while (start < p && n < 127) {
        int c = (unsigned char)*start++;
        if (c == '%' && start + 1 < p) {
            int h1 = start[0], h2 = start[1], a = -1, b = -1;
            if (h1 >= '0' && h1 <= '9') a = h1 - '0'; else if (h1 >= 'a' && h1 <= 'f') a = h1 - 'a' + 10; else if (h1 >= 'A' && h1 <= 'F') a = h1 - 'A' + 10;
            if (h2 >= '0' && h2 <= '9') b = h2 - '0'; else if (h2 >= 'a' && h2 <= 'f') b = h2 - 'a' + 10; else if (h2 >= 'A' && h2 <= 'F') b = h2 - 'A' + 10;
            if (a >= 0 && b >= 0) { c = a * 16 + b; start += 2; }
        }
        clean[n++] = (char)(safe_char(c) && c != '.' ? c : (c == '.' ? '.' : '_'));
    }
    clean[n] = 0;
    while (n > 0 && (clean[n - 1] == ' ' || clean[n - 1] == '.')) clean[--n] = 0;
    if (!n || (n == 1 && clean[0] == '.')) copy_string(clean, sizeof clean, "download.bin");
    const char *ext = strrchr(clean, '.'); int ext_len = ext ? (int)strlen(ext) : 0;
    if (ext_len > 10 || ext == clean) { ext = NULL; ext_len = 0; }
    if ((int)strlen(clean) >= max) {
        int keep = max - 1 - ext_len; if (keep < 1) { keep = max - 1; ext_len = 0; }
        if (max > 1) { memcpy(out, clean, (size_t)keep); out[keep] = 0; }
        if (ext_len) append_string(out, max, ext);
    } else copy_string(out, max, clean);
    if (!out[0]) copy_string(out, max, "download.bin");
}

static int file_exists(const char *name)
{
    char byte; return api->fs_read && api->fs_read(name, &byte, 1) >= 0;
}

int browser_download_unique_name(const char *base, char *out, int max)
{
    if (!base || !base[0] || !out || max < 8) return -1;
    if (max > 32) max = 32;
    if (!file_exists(base)) { copy_string(out, max, base); return out[0] ? 0 : -1; }
    char root[40]; copy_string(root, sizeof root, base);
    const char *ext = strrchr(root, '.');
    char extension[12]; extension[0] = 0;
    if (ext && ext != root && strlen(ext) <= 10) {
        copy_string(extension, sizeof extension, ext);
        root[ext - root] = 0;
    }
    for (int n = 2; n < 1000; n++) {
        char suffix[16]; suffix[0] = 0;
        append_string(suffix, sizeof suffix, "-"); append_number(suffix, sizeof suffix, n);
        int root_max = max - (int)strlen(suffix) - (int)strlen(extension);
        if (root_max < 2) return -1;
        out[0] = 0; copy_string(out, root_max, root);
        append_string(out, max, suffix); append_string(out, max, extension);
        if (!file_exists(out)) return 0;
    }
    return -1;
}

static int persistence_ready(void)
{
    char status[64]; return api->persistence && api->persistence(status, sizeof status) > 0;
}
static void remove_partial(const char *name)
{
    if (api->fs_delete) api->fs_delete(name);
}

int browser_download_save(const char *base, const void *data, unsigned size,
                          char *saved, int saved_max)
{
    if (saved && saved_max > 0) saved[0] = 0;
    if (!data || !size || size > BROWSER_DOWNLOAD_CAP) return -33;
    /* no USB: the file is kept in RAM for this session only */
    char name[32];
    if (browser_download_unique_name(base, name, sizeof name) < 0) return -34;
    int wrote = api->fs_write ? api->fs_write(name, (const char *)data, size) : -1;
    if (wrote != (int)size) { remove_partial(name); return -31; }
    unsigned char *verify = (unsigned char *)api->malloc(size);
    if (!verify) { remove_partial(name); return -36; }
    int got = api->fs_read(name, (char *)verify, size);
    int different = got != (int)size || memcmp(verify, data, size) != 0;
    api->free(verify);
    if (different) { remove_partial(name); return -31; }
    if (saved && saved_max > 0) copy_string(saved, saved_max, name);
    return 0;
}

int browser_download_fetch(const char *url, char *saved, int saved_max)
{
    if (saved && saved_max > 0) saved[0] = 0;
    if (!url || !api->net_get || !api->fs_read || !api->fs_write) return -1;
    char *data = (char *)api->malloc(BROWSER_DOWNLOAD_CAP);
    if (!data) return -36;
    unsigned got = 0; char status[80]; status[0] = 0;
    int r = api->net_get(url, data, BROWSER_DOWNLOAD_CAP, &got, status, sizeof status);
    if (r < 0 || !got || got > BROWSER_DOWNLOAD_CAP) { api->free(data); return r < 0 ? r : -33; }
    char base[32]; browser_download_basename(url, base, sizeof base);
    r = browser_download_save(base, data, got, saved, saved_max);
    api->free(data); return r;
}

const char *browser_download_error(int error)
{
    if (error == -30) return "Verified USB persistence is required; nothing was saved.";
    if (error == -33) return "The file is empty or exceeds 2 MiB; nothing was saved.";
    if (error == -34) return "No unique persistent filename is available.";
    if (error == -36) return "Not enough free memory for this bounded download.";
    if (error == -31) return "Saving or full readback verification failed; file removed.";
    if (error == -37) return "Download cancelled; nothing was saved.";
    if (error == -43) return "The USB stick is full; nothing was saved.";
    if (error == -44) return "The server refused the download.";
    return "Download failed; nothing was saved.";
}

/* links that are files to keep rather than pages to show */
int browser_download_is_file(const char *url)
{
    static const char *const ext[] = { ".exe", ".msi", ".zip", ".7z", ".rar", ".iso", ".img", ".bin",
        ".tar", ".gz", ".tgz", ".xz", ".bz2", ".cab", ".dll", ".bat", ".cmd", ".mp3", ".ogg", ".flac",
        ".wav", ".avi", ".mkv", ".apk", ".deb", ".rpm", ".dmg", ".pdrv", ".wad", ".pak", ".ttf", ".otf", 0 };
    if (!url) return 0;
    const char *end = url; while (*end && *end != '?' && *end != '#') end++;
    int n = (int)(end - url);
    for (int i = 0; ext[i]; i++) {
        int l = (int)strlen(ext[i]);
        if (n > l + 8) {
            int same = 1;
            for (int k = 0; k < l; k++) { int c = end[k - l]; if (c >= 'A' && c <= 'Z') c += 32; if (c != ext[i][k]) { same = 0; break; } }
            if (same) return 1;
        }
    }
    return 0;
}

/* Downloads go into the signed-in account's own folder (C:\Users\<name>\Downloads);
 * the desktop tells us who that is in "session.usr". No account: plain "Downloads/". */
static void dl_folder(char *out, int max)
{
    char b[48]; int n = api->fs_read ? api->fs_read("session.usr", b, 47) : 0;
    copy_string(out, max, "Downloads/");
    if (n < 6 || b[0] != 'U' || b[1] != ' ') return;
    b[n] = 0;
    int i = 2; while (b[i] >= '0' && b[i] <= '9') i++;
    if (b[i] != ' ' || b[i + 2] != ' ' || !b[i + 3]) return;
    copy_string(out, max, "Users/");
    append_string(out, max, b + i + 3);
    append_string(out, max, "/Downloads/");
}

int browser_download_stream(const char *url, char *saved, int saved_max,
                            int (*progress)(void *ctx, unsigned got, unsigned total), void *ctx)
{
    if (saved && saved_max > 0) saved[0] = 0;
    if (!url || api->version < 30 || !api->net_fetch_begin || !api->file_create) return browser_download_fetch(url, saved, saved_max);
    char base[96]; base[0] = 0;
    {   /* the last part of the address, made safe */
        const char *start = url, *p = url;
        while (*p && *p != '?' && *p != '#') { if (*p == '/') start = p + 1; p++; }
        int n = 0;
        while (start < p && n < 90) { int c = (unsigned char)*start++; base[n++] = (char)(safe_char(c) ? c : '_'); }
        base[n] = 0;
        if (!n) copy_string(base, sizeof base, "download.bin");
    }
    char name[128];
    for (int i = 1; i < 200; i++) {
        dl_folder(name, sizeof name);
        if (i == 1) append_string(name, sizeof name, base);
        else {
            char root[96]; copy_string(root, sizeof root, base);
            char *dot = strrchr(root, '.'); char ext[16]; ext[0] = 0;
            if (dot && strlen(dot) < 12) { copy_string(ext, sizeof ext, dot); *dot = 0; }
            append_string(name, sizeof name, root); append_string(name, sizeof name, " (");
            append_number(name, sizeof name, i); append_string(name, sizeof name, ")"); append_string(name, sizeof name, ext);
        }
        unsigned sz;
        if (!api->fs_size || api->fs_size(name, &sz) < 0) break;
    }
    int fh = api->file_create(name, 0);
    if (fh == -4) return -30;
    if (fh == -2) return -43;
    if (fh < 0) return -31;
    int job = api->net_fetch_begin(url, 0, 0, fh, 0);
    for (int w = 0; job == -12 && w < 50; w++) { api->sleep(100); job = api->net_fetch_begin(url, 0, 0, fh, 0); }
    if (job < 0) { api->file_abort(fh); return job; }
    unsigned got = 0, total = 0, last = 0;
    char st[256];
    int rc;
    for (;;) {
        st[0] = 0;
        rc = api->net_fetch_poll(job, &got, &total, st, sizeof st);
        if (rc != 1) break;
        unsigned now = api->ms();
        if (progress && now - last > 200) {
            last = now;
            if (progress(ctx, got, total)) { api->net_fetch_cancel(job); api->file_abort(fh); return -37; }
        }
        api->sleep(20);
    }
    if (rc < 0) { api->file_abort(fh); return rc; }
    int fr = api->file_finish(fh, got);
    if (fr < 0) return fr == -3 ? -43 : -31;
    if (saved && saved_max > 0) copy_string(saved, saved_max, name);
    return 0;
}
