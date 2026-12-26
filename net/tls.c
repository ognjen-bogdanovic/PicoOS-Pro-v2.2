/* tls.c -- TLS 1.2 for the browser: https:// works.
 *
 * One cipher family only, the one nearly every server still offers:
 *     ECDHE (curve X25519)  +  AES-128-GCM  +  SHA-256
 * i.e. TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256 (0xC02F) and the ECDSA twin
 * (0xC02B). Everything below is written from the specifications (RFC 5246,
 * 5288, 7748, NIST SP 800-38D, FIPS 180-4/197) and checked against OpenSSL.
 *
 * HONEST LIMITS -- read these before trusting it with a password:
 *   * It ENCRYPTS the connection, so someone listening on the wire sees
 *     nothing. It does NOT check the server's certificate (there is no list
 *     of trusted authorities in this kernel), so it cannot tell the real
 *     site from an impostor in the middle of the path.
 *   * Random numbers come from the CPU cycle counter, the clock and packet
 *     timing. That is fine for a hobby OS, not what a bank would accept.
 *   * No session reuse, no TLS 1.3, no client certificates.
 *
 * Only 32x32->64 bit multiplies are used, so no 64-bit helper library is
 * needed on this 32-bit kernel.
 */

#include "pico.h"
#include "net.h"
#include "tls.h"

#ifdef TLSDBG
extern int printf(const char *, ...);
#define DBG(...) printf(__VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

typedef unsigned long long u64;
typedef long long i64;
typedef int i32;

/* ---------------------------------------------------------- entropy -- */

static u8  pool[32];
static u32 pool_n;

static u32 cycles(void)
{
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return lo ^ hi;
}

void net_entropy(u32 v)
{
    pool[pool_n & 31] ^= (u8)(v ^ (v >> 8) ^ (v >> 16) ^ cycles());
    pool[(pool_n + 7) & 31] += (u8)(v >> 3);
    pool_n++;
}

/* ----------------------------------------------------------- sha-256 -- */

typedef struct { u32 h[8]; u8 buf[64]; u32 n, lo, hi; } sha_t;

static const u32 K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(sha_t *s, const u8 *p)
{
    u32 w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = ((u32)p[i * 4] << 24) | ((u32)p[i * 4 + 1] << 16) | ((u32)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        u32 S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25);
        u32 ch = (e & f) ^ (~e & g);
        u32 t1 = h + S1 + ch + K256[i] + w[i];
        u32 S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22);
        u32 mj = (a & b) ^ (a & c) ^ (b & c);
        u32 t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha_init(sha_t *s)
{
    static const u32 iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    for (int i = 0; i < 8; i++) s->h[i] = iv[i];
    s->n = s->lo = s->hi = 0;
}

static void sha_update(sha_t *s, const u8 *d, u32 len)
{
    u32 old = s->lo;
    s->lo += len;
    if (s->lo < old) s->hi++;
    while (len) {
        u32 take = 64 - s->n;
        if (take > len) take = len;
        memcpy(s->buf + s->n, d, take);
        s->n += take; d += take; len -= take;
        if (s->n == 64) { sha_block(s, s->buf); s->n = 0; }
    }
}

static void sha_final(sha_t *s, u8 *out)
{
    u32 lo = s->lo, hi = s->hi;                       /* byte counts */
    u8 pad[72];
    u32 padlen = (s->n < 56) ? 56 - s->n : 120 - s->n;
    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    u32 bits_hi = (hi << 3) | (lo >> 29), bits_lo = lo << 3;
    sha_update(s, pad, padlen);
    u8 L[8] = { (u8)(bits_hi >> 24), (u8)(bits_hi >> 16), (u8)(bits_hi >> 8), (u8)bits_hi,
                (u8)(bits_lo >> 24), (u8)(bits_lo >> 16), (u8)(bits_lo >> 8), (u8)bits_lo };
    sha_update(s, L, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (u8)(s->h[i] >> 24); out[i * 4 + 1] = (u8)(s->h[i] >> 16);
        out[i * 4 + 2] = (u8)(s->h[i] >> 8); out[i * 4 + 3] = (u8)s->h[i];
    }
}

void tls_sha256(const u8 *d, u32 len, u8 *out)
{
    sha_t s; sha_init(&s); sha_update(&s, d, len); sha_final(&s, out);
}

static void hmac2(const u8 *key, u32 klen, const u8 *d1, u32 l1, const u8 *d2, u32 l2, u8 *out)
{
    u8 k[64], ip[64], op[64], inner[32];
    memset(k, 0, 64);
    if (klen > 64) tls_sha256(key, klen, k); else memcpy(k, key, klen);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    sha_t s;
    sha_init(&s); sha_update(&s, ip, 64); sha_update(&s, d1, l1); sha_update(&s, d2, l2); sha_final(&s, inner);
    sha_init(&s); sha_update(&s, op, 64); sha_update(&s, inner, 32); sha_final(&s, out);
}

void tls_hmac256(const u8 *key, u32 klen, const u8 *d, u32 l, u8 *out) { hmac2(key, klen, d, l, 0, 0, out); }

/* TLS 1.2 PRF = P_SHA256(secret, label + seed) */
static void prf(const u8 *secret, u32 slen, const char *label, const u8 *s1, u32 l1,
                const u8 *s2, u32 l2, u8 *out, u32 outlen)
{
    u8 seed[96];
    u32 ll = (u32)strlen(label), sl = 0;
    memcpy(seed, label, ll); sl = ll;
    memcpy(seed + sl, s1, l1); sl += l1;
    memcpy(seed + sl, s2, l2); sl += l2;
    u8 A[32], blk[32];
    hmac2(secret, slen, seed, sl, 0, 0, A);
    u32 done = 0;
    while (done < outlen) {
        hmac2(secret, slen, A, 32, seed, sl, blk);
        u32 take = outlen - done < 32 ? outlen - done : 32;
        memcpy(out + done, blk, take);
        done += take;
        hmac2(secret, slen, A, 32, 0, 0, A);
    }
}

void tls_prf(const u8 *secret, u32 slen, const char *label, const u8 *seed1, u32 l1,
             const u8 *seed2, u32 l2, u8 *out, u32 outlen)
{
    prf(secret, slen, label, seed1, l1, seed2, l2, out, outlen);
}

static void rand_bytes(u8 *out, u32 n)
{
    static u32 ctr;
    u8 blk[32];
    while (n) {
        sha_t s;
        u32 t = timer_ms(), c = cycles();
        sha_init(&s);
        sha_update(&s, pool, 32);
        sha_update(&s, (u8 *)&ctr, 4); sha_update(&s, (u8 *)&t, 4); sha_update(&s, (u8 *)&c, 4);
        sha_final(&s, blk);
        ctr++;
        memcpy(pool, blk, 32);
        u32 take = n < 16 ? n : 16;                  /* only half of each hash leaves the pool */
        memcpy(out, blk, take);
        out += take; n -= take;
    }
}

void tls_random(u8 *out, u32 n) { rand_bytes(out, n); }

/* --------------------------------------------------------------- aes -- */

static const u8 SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static u8 xt(u8 x) { return (u8)((x << 1) ^ ((x >> 7) * 0x1b)); }

static void aes_expand(u8 *rk, const u8 *key)
{
    memcpy(rk, key, 16);
    u8 rc = 1;
    for (int i = 16; i < 176; i += 4) {
        u8 t[4];
        memcpy(t, rk + i - 4, 4);
        if ((i & 15) == 0) {
            u8 x = t[0];
            t[0] = (u8)(SBOX[t[1]] ^ rc); t[1] = SBOX[t[2]]; t[2] = SBOX[t[3]]; t[3] = SBOX[x];
            rc = xt(rc);
        }
        for (int k = 0; k < 4; k++) rk[i + k] = rk[i - 16 + k] ^ t[k];
    }
}

void tls_aes_block(const u8 *rk, const u8 *in, u8 *out)
{
    u8 s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= 10; r++) {
        u8 t[16];
        for (int i = 0; i < 16; i++) t[i] = SBOX[s[i]];
        /* shift rows */
        u8 u[16];
        for (int c = 0; c < 4; c++) for (int row = 0; row < 4; row++) u[c * 4 + row] = t[((c + row) & 3) * 4 + row];
        if (r < 10) {
            for (int c = 0; c < 4; c++) {
                u8 *p = u + c * 4;
                u8 a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
                u8 all = a0 ^ a1 ^ a2 ^ a3;
                p[0] = a0 ^ all ^ xt(a0 ^ a1);
                p[1] = a1 ^ all ^ xt(a1 ^ a2);
                p[2] = a2 ^ all ^ xt(a2 ^ a3);
                p[3] = a3 ^ all ^ xt(a3 ^ a0);
            }
        }
        for (int i = 0; i < 16; i++) s[i] = u[i] ^ rk[r * 16 + i];
    }
    memcpy(out, s, 16);
}

/* ----------------------------------------------------- gcm (4-bit table) -- */

typedef struct { u8 rk[176]; u64 hh[16], hl[16]; } gcm_t;

static const u64 last4[16] = {
    0x0000, 0x1c20, 0x3840, 0x2460, 0x7080, 0x6ca0, 0x48c0, 0x54e0,
    0xe100, 0xfd20, 0xd940, 0xc560, 0x9180, 0x8da0, 0xa9c0, 0xb5e0 };

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void put_be32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u64 mk64(u32 hi, u32 lo) { return ((u64)hi << 32) | lo; }

static void gcm_init(gcm_t *g, const u8 *key)
{
    u8 z[16], h[16];
    memset(z, 0, 16);
    aes_expand(g->rk, key);
    tls_aes_block(g->rk, z, h);
    u64 vh = mk64(be32(h), be32(h + 4)), vl = mk64(be32(h + 8), be32(h + 12));
    g->hl[8] = vl; g->hh[8] = vh; g->hh[0] = 0; g->hl[0] = 0;
    for (int i = 4; i > 0; i >>= 1) {
        u32 T = (u32)(vl & 1) * 0xe1000000u;
        vl = (vh << 63) | (vl >> 1);
        vh = (vh >> 1) ^ ((u64)T << 32);
        g->hl[i] = vl; g->hh[i] = vh;
    }
    for (int i = 2; i < 16; i <<= 1)
        for (int j = 1; j < i; j++) { g->hh[i + j] = g->hh[i] ^ g->hh[j]; g->hl[i + j] = g->hl[i] ^ g->hl[j]; }
}

static void gmult(const gcm_t *g, u8 *x)
{
    u32 lo = x[15] & 15;
    u64 zh = g->hh[lo], zl = g->hl[lo];
    for (int i = 15; i >= 0; i--) {
        lo = x[i] & 15;
        u32 hi = (x[i] >> 4) & 15;
        u32 rem;
        if (i != 15) {
            rem = (u32)(zl & 15);
            zl = (zh << 60) | (zl >> 4); zh = zh >> 4;
            zh ^= last4[rem] << 48;
            zh ^= g->hh[lo]; zl ^= g->hl[lo];
        }
        rem = (u32)(zl & 15);
        zl = (zh << 60) | (zl >> 4); zh = zh >> 4;
        zh ^= last4[rem] << 48;
        zh ^= g->hh[hi]; zl ^= g->hl[hi];
    }
    put_be32(x, (u32)(zh >> 32)); put_be32(x + 4, (u32)zh);
    put_be32(x + 8, (u32)(zl >> 32)); put_be32(x + 12, (u32)zl);
}

static void ghash_upd(const gcm_t *g, u8 *y, const u8 *d, u32 len)
{
    while (len) {
        u32 n = len < 16 ? len : 16;
        for (u32 i = 0; i < n; i++) y[i] ^= d[i];
        gmult(g, y);
        d += n; len -= n;
    }
}

/* nonce is 12 bytes. enc=1: in is plaintext, tag is produced.
 * enc=0: in is ciphertext, returns 0 if the tag matches. */
static int gcm_run(const gcm_t *g, const u8 *nonce, const u8 *aad, u32 aadlen,
                   const u8 *in, u32 len, u8 *out, u8 *tag, int enc)
{
    u8 y[16], ctr[16], ks[16], j0[16];
    memset(y, 0, 16);
    ghash_upd(g, y, aad, aadlen);
    memcpy(ctr, nonce, 12);
    put_be32(ctr + 12, 1);
    memcpy(j0, ctr, 16);

    if (!enc) ghash_upd(g, y, in, len);
    u32 c = 2;
    for (u32 off = 0; off < len; off += 16) {
        put_be32(ctr + 12, c++);
        tls_aes_block(g->rk, ctr, ks);
        u32 n = len - off < 16 ? len - off : 16;
        for (u32 i = 0; i < n; i++) out[off + i] = in[off + i] ^ ks[i];
    }
    if (enc) ghash_upd(g, y, out, len);

    u8 lens[16];
    memset(lens, 0, 16);
    put_be32(lens + 4, aadlen * 8);
    put_be32(lens + 12, len * 8);
    for (int i = 0; i < 16; i++) y[i] ^= lens[i];
    gmult(g, y);
    tls_aes_block(g->rk, j0, ks);
    u8 t[16];
    for (int i = 0; i < 16; i++) t[i] = y[i] ^ ks[i];
    if (enc) { memcpy(tag, t, 16); return 0; }
    u8 diff = 0;
    for (int i = 0; i < 16; i++) diff |= (u8)(t[i] ^ tag[i]);
    return diff ? -1 : 0;
}

/* for the self-test on the PC */
void tls_gcm_encrypt(const u8 *key, const u8 *nonce, const u8 *aad, u32 aadlen,
                     const u8 *in, u32 len, u8 *out, u8 *tag)
{
    gcm_t g; gcm_init(&g, key);
    gcm_run(&g, nonce, aad, aadlen, in, len, out, tag, 1);
}
int tls_gcm_decrypt(const u8 *key, const u8 *nonce, const u8 *aad, u32 aadlen,
                    const u8 *in, u32 len, u8 *out, const u8 *tag)
{
    gcm_t g; gcm_init(&g, key);
    return gcm_run(&g, nonce, aad, aadlen, in, len, out, (u8 *)tag, 0);
}

/* ------------------------------------------------------------ x25519 -- */
/* Field arithmetic mod 2^255-19 on sixteen 16-bit limbs (after TweetNaCl).
 * Limbs are 32-bit and every product is widened to 64 bits explicitly, so
 * the compiler emits one `imul` and never calls a 64-bit helper. */

typedef i64 gf[16];

static void car(gf o)
{
    for (int i = 0; i < 16; i++) {
        o[i] += (1 << 16);
        i64 c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        /* Multiplication is defined for negative c; left-shifting it is UB. */
        o[i] -= c * 65536;
    }
}
static void sel(gf p, gf q, i32 b)
{
    i64 c = ~(i64)(b - 1);
    for (int i = 0; i < 16; i++) { i64 t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
static void fe_pack(u8 *o, const gf n)
{
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car(t); car(t); car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1); m[i - 1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        i32 b = (i32)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) { o[2 * i] = (u8)(t[i] & 0xff); o[2 * i + 1] = (u8)((t[i] >> 8) & 0xff); }
}
static void fe_unpack(gf o, const u8 *n)
{
    for (int i = 0; i < 16; i++) o[i] = n[2 * i] + ((i64)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}
static void fadd(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void fsub(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void fmul(gf o, const gf a, const gf b)
{
    i64 t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i + j] += (i64)(i32)a[i] * (i32)b[j];   /* limbs are small: one widening imul */
    for (int i = 0; i < 15; i++) t[i] += t[i + 16] * 38;
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car(o); car(o);
}
static void fsq(gf o, const gf a) { fmul(o, a, a); }
static void finv(gf o, const gf in)
{
    gf c;
    for (int a = 0; a < 16; a++) c[a] = in[a];
    for (int a = 253; a >= 0; a--) { fsq(c, c); if (a != 2 && a != 4) fmul(c, c, in); }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

void tls_x25519(u8 *out, const u8 *scalar, const u8 *point)
{
    static const gf c121665 = { 0xDB41, 1 };
    u8 z[32];
    gf x, a, b, c, d, e, f;
    memcpy(z, scalar, 32);
    z[31] = (u8)((z[31] & 127) | 64);
    z[0] &= 248;
    fe_unpack(x, point);
    for (int i = 0; i < 16; i++) { b[i] = x[i]; d[i] = a[i] = c[i] = 0; }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        i32 r = (z[i >> 3] >> (i & 7)) & 1;
        sel(a, b, r); sel(c, d, r);
        fadd(e, a, c); fsub(a, a, c); fadd(c, b, d); fsub(b, b, d);
        fsq(d, e); fsq(f, a); fmul(a, c, a); fmul(c, b, e);
        fadd(e, a, c); fsub(a, a, c); fsq(b, a); fsub(c, d, f);
        fmul(a, c, c121665); fadd(a, a, d); fmul(c, c, a); fmul(a, d, f);
        fmul(d, b, x); fsq(b, e);
        sel(a, b, r); sel(c, d, r);
    }
    finv(c, c);
    fmul(a, a, c);
    fe_pack(out, a);
}

/* ------------------------------------------------------- the session -- */

#define REC_MAX 16640

typedef struct {
    int  fd, up, closed;
    gcm_t wr, rd;
    u8   iv_w[4], iv_r[4];
    u32  seq_w_hi, seq_w_lo, seq_r_hi, seq_r_lo;
    u8  *rec;                       /* one record on the wire           */
    u8  *dec;                       /* decrypted application data       */
    u32  dpos, dlen;
} sess_t;

static sess_t *cur;

static void errmsg(char *err, int errlen, const char *m)
{
    if (!err || errlen < 2) return;
    int i = 0;
    while (m[i] && i < errlen - 1) { err[i] = m[i]; i++; }
    err[i] = 0;
}

static int read_full(int fd, u8 *buf, u32 n, u32 timeout)
{
    u32 got = 0, t0 = timer_ms();
    while (got < n) {
        u32 left = timeout > (u32)(timer_ms() - t0) ? timeout - (u32)(timer_ms() - t0) : 1;
        int r = tcp_read(fd, buf + got, n - got, left);
        if (r <= 0) return -1;
        got += (u32)r;
    }
    return 0;
}

static int send_rec(sess_t *s, u8 type, const u8 *d, u32 len)
{
    u8 *p = s->rec;
    p[0] = type; p[1] = 3; p[2] = 3; p[3] = (u8)(len >> 8); p[4] = (u8)len;
    memcpy(p + 5, d, len);
    return tcp_write(s->fd, p, len + 5, 8000) == (int)(len + 5) ? 0 : -1;
}

static void seq_bytes(u8 *o, u32 hi, u32 lo) { put_be32(o, hi); put_be32(o + 4, lo); }

static int send_enc(sess_t *s, u8 type, const u8 *d, u32 len)
{
    u8 *p = s->rec;
    u8 nonce[12], aad[13];
    memcpy(nonce, s->iv_w, 4);
    seq_bytes(nonce + 4, s->seq_w_hi, s->seq_w_lo);
    seq_bytes(aad, s->seq_w_hi, s->seq_w_lo);
    aad[8] = type; aad[9] = 3; aad[10] = 3; aad[11] = (u8)(len >> 8); aad[12] = (u8)len;
    u32 plen = 8 + len + 16;
    p[0] = type; p[1] = 3; p[2] = 3; p[3] = (u8)(plen >> 8); p[4] = (u8)plen;
    memcpy(p + 5, nonce + 4, 8);
    gcm_run(&s->wr, nonce, aad, 13, d, len, p + 13, p + 13 + len, 1);
    if (++s->seq_w_lo == 0) s->seq_w_hi++;
    return tcp_write(s->fd, p, plen + 5, 8000) == (int)(plen + 5) ? 0 : -1;
}

/* Reads one record. Waits `first_ms` for it to start, then it must finish. */
static int read_rec(sess_t *s, u8 *type, u32 *len, u32 first_ms)
{
    u8 h[5];
    int r = tcp_read(s->fd, h, 1, first_ms);
    if (r == 0) return 0;                          /* the peer closed */
    if (r < 0) return -2;                          /* nothing arrived */
    if (read_full(s->fd, h + 1, 4, 10000) < 0) return -1;
    u32 l = ((u32)h[3] << 8) | h[4];
    if (l > REC_MAX - 5) return -1;
    if (read_full(s->fd, s->rec, l, 10000) < 0) return -1;
    *type = h[0];
    *len = l;
    return 1;
}

/* decrypt the record sitting in s->rec; plaintext lands in s->dec */
static int decrypt_rec(sess_t *s, u8 type, u32 len, u32 *plain)
{
    if (len < 24) return -1;
    u32 pl = len - 24;
    u8 nonce[12], aad[13];
    memcpy(nonce, s->iv_r, 4);
    memcpy(nonce + 4, s->rec, 8);
    seq_bytes(aad, s->seq_r_hi, s->seq_r_lo);
    aad[8] = type; aad[9] = 3; aad[10] = 3; aad[11] = (u8)(pl >> 8); aad[12] = (u8)pl;
    if (gcm_run(&s->rd, nonce, aad, 13, s->rec + 8, pl, s->dec, s->rec + 8 + pl, 0) < 0) return -1;
    if (++s->seq_r_lo == 0) s->seq_r_hi++;
    *plain = pl;
    return 0;
}

/* handshake message stream: hashes everything, keeps the small messages */
typedef struct {
    int  stage; u8 hdr[4]; u32 hdrn, type, blen, bgot; int keep;
    u8   msg[2048];
    sha_t th;
    u8   srv_rand[32], srv_pub[32];
    u16  suite;
    int  got_hello, got_kx, done;
    const char *fail;
} hs_t;

static void hs_msg(hs_t *h, u32 type, const u8 *b, u32 len)
{
    if (type == 2) {                                     /* ServerHello */
        if (len < 38 || b[0] != 3 || b[1] != 3) { h->fail = "server does not speak TLS 1.2"; return; }
        memcpy(h->srv_rand, b + 2, 32);
        u32 sid = b[34];
        if (35 + sid + 3 > len) { h->fail = "short ServerHello"; return; }
        h->suite = (u16)((b[35 + sid] << 8) | b[36 + sid]);
        if (h->suite != 0xC02F && h->suite != 0xC02B) { h->fail = "server chose a cipher we do not have"; return; }
        h->got_hello = 1;
    } else if (type == 12) {                             /* ServerKeyExchange */
        if (len < 37 || b[0] != 3 || b[1] != 0x00 || b[2] != 0x1D || b[3] != 32) { h->fail = "server insists on a curve we lack (needs X25519)"; return; }
        memcpy(h->srv_pub, b + 4, 32);
        h->got_kx = 1;
    } else if (type == 14) {
        h->done = 1;
    }
}

static void hs_feed(hs_t *h, const u8 *d, u32 n)
{
    while (n && !h->fail) {
        if (h->stage == 0) {
            while (n && h->hdrn < 4) h->hdr[h->hdrn++] = *d++, n--;
            if (h->hdrn < 4) return;
            sha_update(&h->th, h->hdr, 4);
            h->type = h->hdr[0];
            h->blen = ((u32)h->hdr[1] << 16) | ((u32)h->hdr[2] << 8) | h->hdr[3];
            h->bgot = 0; h->hdrn = 0; h->stage = 1;
            h->keep = h->type != 11 && h->blen <= sizeof h->msg;
            if (h->blen == 0) { hs_msg(h, h->type, h->msg, 0); h->stage = 0; }
        } else {
            u32 m = h->blen - h->bgot;
            if (m > n) m = n;
            sha_update(&h->th, d, m);
            if (h->keep) memcpy(h->msg + h->bgot, d, m);
            h->bgot += m; d += m; n -= m;
            if (h->bgot == h->blen) {
                if (h->keep) hs_msg(h, h->type, h->msg, h->blen);
                h->stage = 0;
            }
        }
    }
}

static void put16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }

static u32 build_hello(u8 *o, const u8 *rnd, const char *host)
{
    u32 hl = (u32)strlen(host);
    u8 *p = o;
    *p++ = 1; p += 3;                                    /* length filled in below */
    *p++ = 3; *p++ = 3;
    memcpy(p, rnd, 32); p += 32;
    *p++ = 0;                                            /* no session id */
    put16(p, 4); p += 2; put16(p, 0xC02F); put16(p + 2, 0xC02B); p += 4;
    *p++ = 1; *p++ = 0;                                  /* null compression */
    u8 *ext = p; p += 2;
    /* server_name */
    put16(p, 0); put16(p + 2, hl + 5); put16(p + 4, hl + 3); p[6] = 0; put16(p + 7, hl); memcpy(p + 9, host, hl); p += 9 + hl;
    /* supported_groups: x25519 first (the only one we can do). secp256r1 is listed
     * because servers with an ECDSA certificate refuse any client that does not
     * name the curve of their certificate; they still pick x25519 for the key. */
    put16(p, 10); put16(p + 2, 6); put16(p + 4, 4); put16(p + 6, 0x001D); put16(p + 8, 0x0017); p += 10;
    /* ec_point_formats: uncompressed */
    put16(p, 11); put16(p + 2, 2); p[4] = 1; p[5] = 0; p += 6;
    /* signature_algorithms */
    {
        static const u16 sa[] = { 0x0804, 0x0805, 0x0401, 0x0501, 0x0403, 0x0503, 0x0201 };
        put16(p, 13); put16(p + 2, 2 + sizeof sa); put16(p + 4, sizeof sa); p += 6;
        for (unsigned i = 0; i < sizeof sa / sizeof sa[0]; i++) { put16(p, sa[i]); p += 2; }
    }
    /* renegotiation_info (empty) */
    put16(p, 0xFF01); put16(p + 2, 1); p[4] = 0; p += 5;
    put16(ext, (u32)(p - ext - 2));
    u32 body = (u32)(p - o) - 4;
    o[1] = (u8)(body >> 16); o[2] = (u8)(body >> 8); o[3] = (u8)body;
    return (u32)(p - o);
}

int tls_open(int fd, const char *host, char *err, int errlen)
{
    if (cur) tls_close();
    static const u8 base[32] = { 9 };
    sess_t *s = (sess_t *)kmalloc(sizeof *s);
    hs_t *h = (hs_t *)kmalloc(sizeof *h);
    if (!s || !h) { if (s) kfree(s); if (h) kfree(h); errmsg(err, errlen, "out of memory"); return -1; }
    memset(s, 0, sizeof *s);
    memset(h, 0, sizeof *h);
    s->fd = fd;
    s->rec = (u8 *)kmalloc(REC_MAX);
    s->dec = (u8 *)kmalloc(REC_MAX);
    if (!s->rec || !s->dec) { errmsg(err, errlen, "out of memory"); goto fail; }

    u8 crand[32], priv[32], pub[32], hello[400];
    rand_bytes(crand, 32);
    rand_bytes(priv, 32);
    tls_x25519(pub, priv, base);

    sha_init(&h->th);
    u32 hl = build_hello(hello, crand, host);
    sha_update(&h->th, hello, hl);
    if (send_rec(s, 22, hello, hl) < 0) { errmsg(err, errlen, "could not send the hello"); goto fail; }

    /* ---- the server's side of the hello ---- */
    u32 t0 = timer_ms();
    while (!h->done && !h->fail) {
        u8 type; u32 len;
        if ((u32)(timer_ms() - t0) > 20000) { errmsg(err, errlen, "handshake timed out"); goto fail; }
        int r = read_rec(s, &type, &len, 8000);
        if (r <= 0) { errmsg(err, errlen, r == 0 ? "server hung up during the handshake" : "no answer to the hello"); goto fail; }
        if (type == 21) { errmsg(err, errlen, "server refused the handshake (alert)"); goto fail; }
        if (type == 22) hs_feed(h, s->rec, len);
    }
    if (h->fail) { errmsg(err, errlen, h->fail); goto fail; }
    if (!h->got_hello || !h->got_kx) { errmsg(err, errlen, "server sent an incomplete handshake"); goto fail; }

    /* ---- keys ---- */
    u8 pre[32], master[48], kb[40];
    tls_x25519(pre, priv, h->srv_pub);
    prf(pre, 32, "master secret", crand, 32, h->srv_rand, 32, master, 48);
    prf(master, 48, "key expansion", h->srv_rand, 32, crand, 32, kb, 40);
    gcm_init(&s->wr, kb);
    gcm_init(&s->rd, kb + 16);
    memcpy(s->iv_w, kb + 32, 4);
    memcpy(s->iv_r, kb + 36, 4);
    memset(pre, 0, sizeof pre);
    memset(priv, 0, sizeof priv);

    /* ---- our key, change cipher spec, Finished ---- */
    u8 cke[37];
    cke[0] = 16; cke[1] = 0; cke[2] = 0; cke[3] = 33; cke[4] = 32;
    memcpy(cke + 5, pub, 32);
    sha_update(&h->th, cke, 37);
    if (send_rec(s, 22, cke, 37) < 0) { errmsg(err, errlen, "send failed"); goto fail; }
    { u8 one = 1; if (send_rec(s, 20, &one, 1) < 0) { errmsg(err, errlen, "send failed"); goto fail; } }

    u8 digest[32], fin[16];
    { sha_t c = h->th; sha_final(&c, digest); }
    fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = 12;
    prf(master, 48, "client finished", digest, 32, (const u8 *)"", 0, fin + 4, 12);
    sha_update(&h->th, fin, 16);                         /* the server's check covers ours too */
    if (send_enc(s, 22, fin, 16) < 0) { errmsg(err, errlen, "send failed"); goto fail; }

    /* ---- the server's Finished ---- */
    for (;;) {
        u8 type; u32 len;
        int r = read_rec(s, &type, &len, 10000);
        if (r <= 0) { errmsg(err, errlen, "server went quiet before finishing"); goto fail; }
        if (type == 21) { errmsg(err, errlen, "server rejected our handshake (alert)"); goto fail; }
        if (type == 20) continue;                        /* its change cipher spec */
        if (type != 22) continue;
        u32 pl;
        if (decrypt_rec(s, type, len, &pl) < 0 || pl != 16 || s->dec[0] != 20) {
            errmsg(err, errlen, "server's Finished did not decrypt (keys differ)"); goto fail;
        }
        u8 want[12];
        { sha_t c = h->th; sha_final(&c, digest); }
        prf(master, 48, "server finished", digest, 32, (const u8 *)"", 0, want, 12);
        u8 diff = 0;
        for (int i = 0; i < 12; i++) diff |= (u8)(want[i] ^ s->dec[4 + i]);
        if (diff) { errmsg(err, errlen, "server's Finished does not match"); goto fail; }
        break;
    }
    memset(master, 0, sizeof master);
    kfree(h);
    s->up = 1;
    cur = s;
    return 0;

fail:
    if (s->rec) kfree(s->rec);
    if (s->dec) kfree(s->dec);
    kfree(s);
    kfree(h);
    return -1;
}

int tls_active(void) { return cur && cur->up; }

int tls_send(const u8 *data, u32 len)
{
    sess_t *s = cur;
    if (!s || !s->up || s->closed) return -1;
    while (len) {
        u32 n = len > 16000 ? 16000 : len;
        if (send_enc(s, 23, data, n) < 0) return -1;
        data += n; len -= n;
    }
    return 0;
}

int tls_read(u8 *out, u32 max, u32 timeout_ms)
{
    sess_t *s = cur;
    if (!s || !s->up) return -1;
    while (s->dpos == s->dlen) {
        if (s->closed) return 0;
        u8 type; u32 len;
        int r = read_rec(s, &type, &len, timeout_ms);
        DBG("  tls_read: read_rec=%d type=%d len=%u seq_r=%u\n", r, r > 0 ? type : -1, r > 0 ? len : 0, s->seq_r_lo);
        if (r == 0) { s->closed = 1; return 0; }
        if (r == -2) return -1;
        if (r < 0) { s->closed = 1; return -1; }
        u32 pl;
        if (decrypt_rec(s, type, len, &pl) < 0) { DBG("  tls_read: DECRYPT FAILED type=%d len=%u\n", type, len); s->closed = 1; return -1; }
        if (type == 21) { s->closed = 1; return 0; }     /* close_notify or fatal: either way, done */
        if (type == 23) { s->dpos = 0; s->dlen = pl; }
    }
    u32 n = s->dlen - s->dpos;
    if (n > max) n = max;
    memcpy(out, s->dec + s->dpos, n);
    s->dpos += n;
    return (int)n;
}

void tls_close(void)
{
    sess_t *s = cur;
    if (!s) return;
    if (s->up && !s->closed) { u8 a[2] = { 1, 0 }; send_enc(s, 21, a, 2); }   /* close_notify */
    cur = NULL;
    kfree(s->rec); kfree(s->dec);
    kfree(s);
}
