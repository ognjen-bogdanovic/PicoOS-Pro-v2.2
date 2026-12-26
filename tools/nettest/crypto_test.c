#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico.h"
#include "net.h"
u32 timer_ms(void) { return 1234; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
int tcp_read(int a, u8 *b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return -1; }
int tcp_write(int a, const u8 *b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return -1; }
void tls_sha256(const u8 *, u32, u8 *);
void tls_hmac256(const u8 *, u32, const u8 *, u32, u8 *);
void tls_prf(const u8 *, u32, const char *, const u8 *, u32, const u8 *, u32, u8 *, u32);
void tls_x25519(u8 *, const u8 *, const u8 *);
void tls_gcm_encrypt(const u8 *, const u8 *, const u8 *, u32, const u8 *, u32, u8 *, u8 *);
int  tls_gcm_decrypt(const u8 *, const u8 *, const u8 *, u32, const u8 *, u32, u8 *, const u8 *);
static void hex(const u8 *p, int n) { for (int i = 0; i < n; i++) printf("%02x", p[i]); printf("\n"); }
static int unhex(const char *s, u8 *o) { int n = 0; while (s[0] && s[1]) { unsigned v; sscanf(s, "%2x", &v); o[n++] = (u8)v; s += 2; } return n; }
int main(int argc, char **argv)
{
    (void)argc;
    u8 a[4096], b[4096], c[4096], d[4096], t[16];
    const char *cmd = argv[1];
    if (!strcmp(cmd, "sha")) { int n = unhex(argv[2], a); tls_sha256(a, (u32)n, b); hex(b, 32); }
    else if (!strcmp(cmd, "hmac")) { int k = unhex(argv[2], a), m = unhex(argv[3], b); tls_hmac256(a, (u32)k, b, (u32)m, c); hex(c, 32); }
    else if (!strcmp(cmd, "prf")) { int k = unhex(argv[2], a), s1 = unhex(argv[4], b), s2 = unhex(argv[5], c); tls_prf(a, (u32)k, argv[3], b, (u32)s1, c, (u32)s2, d, (u32)atoi(argv[6])); hex(d, atoi(argv[6])); }
    else if (!strcmp(cmd, "x25519")) { unhex(argv[2], a); unhex(argv[3], b); tls_x25519(c, a, b); hex(c, 32); }
    else if (!strcmp(cmd, "gcm")) {
        u8 key[16], nonce[12]; unhex(argv[2], key); unhex(argv[3], nonce);
        int al = unhex(argv[4], a), pl = unhex(argv[5], b);
        tls_gcm_encrypt(key, nonce, a, (u32)al, b, (u32)pl, c, t);
        hex(c, pl); hex(t, 16);
        tls_gcm_decrypt(key, nonce, a, (u32)al, c, (u32)pl, d, t) == 0 && !memcmp(d, b, (size_t)pl) ? puts("roundtrip ok") : puts("roundtrip FAIL");
    }
    return 0;
}
