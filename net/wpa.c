/* wpa.c -- the key maths of WPA2-Personal (IEEE 802.11i), written for PicoOS:
 * SHA-1, HMAC, PBKDF2 (password -> master key) and the PRF that turns the
 * master key and both nonces into the session keys. */
#include "pico.h"
#include "wpa.h"

typedef struct { u32 h[5]; u8 buf[64]; u32 len; } sha1_t;

static u32 rol(u32 x, int n) { return (x << n) | (x >> (32 - n)); }

static void sha1_block(sha1_t *s, const u8 *p)
{
    u32 w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 16; i++, p += 4)
        w[i] = ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    for (int i = 0; i < 80; i++) {
        u32 f = i < 20 ? ((b & c) | (~b & d)) + 0x5A827999u
              : i < 40 ? (b ^ c ^ d) + 0x6ED9EBA1u
              : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDCu
                       : (b ^ c ^ d) + 0xCA62C1D6u;
        u32 t = rol(a, 5) + f + e + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void sha1_init(sha1_t *s)
{
    s->h[0] = 0x67452301u; s->h[1] = 0xEFCDAB89u; s->h[2] = 0x98BADCFEu;
    s->h[3] = 0x10325476u; s->h[4] = 0xC3D2E1F0u; s->len = 0;
}

static void sha1_add(sha1_t *s, const u8 *p, u32 n)
{
    while (n--) {
        s->buf[s->len++ & 63] = *p++;
        if (!(s->len & 63)) sha1_block(s, s->buf);
    }
}

static void sha1_end(sha1_t *s, u8 out[20])
{
    u32 bits = s->len * 8;
    u8 b = 0x80, z = 0, l[8] = { 0, 0, 0, 0, bits >> 24, bits >> 16, bits >> 8, bits };
    sha1_add(s, &b, 1);
    while ((s->len & 63) != 56) sha1_add(s, &z, 1);
    sha1_add(s, l, 8);
    for (int i = 0; i < 20; i++) out[i] = s->h[i / 4] >> (24 - 8 * (i & 3));
}

void hmac_sha1(const u8 *key, u32 klen, const u8 *msg, u32 mlen, u8 out[20])
{
    u8 k[64], pad[64], inner[20];
    sha1_t s;
    memset(k, 0, sizeof k);
    if (klen > 64) { sha1_init(&s); sha1_add(&s, key, klen); sha1_end(&s, k); }
    else memcpy(k, key, klen);
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    sha1_init(&s); sha1_add(&s, pad, 64); sha1_add(&s, msg, mlen); sha1_end(&s, inner);
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5C;
    sha1_init(&s); sha1_add(&s, pad, 64); sha1_add(&s, inner, 20); sha1_end(&s, out);
}

/* PBKDF2-HMAC-SHA1, 4096 rounds, 32 bytes: the pairwise master key */
void wpa_pmk(const char *pass, const u8 *ssid, u32 ssid_len, u8 pmk[32])
{
    u8 salt[36], u[20], t[20];
    u32 plen = strlen(pass);
    if (ssid_len > 32) ssid_len = 32;
    memcpy(salt, ssid, ssid_len);
    for (int block = 1; block <= 2; block++) {
        memset(salt + ssid_len, 0, 4);
        salt[ssid_len + 3] = block;
        hmac_sha1((const u8 *)pass, plen, salt, ssid_len + 4, u);
        memcpy(t, u, 20);
        for (int i = 1; i < 4096; i++) {
            hmac_sha1((const u8 *)pass, plen, u, 20, u);
            for (int j = 0; j < 20; j++) t[j] ^= u[j];
        }
        memcpy(pmk + (block - 1) * 20, t, block == 1 ? 20 : 12);
    }
}

/* the 802.11 PRF: HMAC(key, label || 0 || data || counter), repeated */
void wpa_prf(const u8 *key, u32 klen, const char *label,
             const u8 *data, u32 dlen, u8 *out, u32 olen)
{
    u8 in[128], h[20];
    u32 l = strlen(label);
    if (l + dlen + 2 > sizeof in) return;
    memcpy(in, label, l);
    in[l] = 0;
    memcpy(in + l + 1, data, dlen);
    for (u32 i = 0; olen; i++) {
        u32 n = olen < 20 ? olen : 20;
        in[l + 1 + dlen] = i;
        hmac_sha1(key, klen, in, l + 2 + dlen, h);
        memcpy(out, h, n);
        out += n; olen -= n;
    }
}
