/* gl3d.c -- a software 3D renderer, and a demo that shows it off
 *
 * "3D drivers" for a machine like this means one honest thing: there is no
 * GPU driver to load, so the graphics card is used as what every card can
 * be -- a flat sheet of pixels -- and the third dimension is done in
 * integer arithmetic on the CPU. No floating point, no libm.
 *
 * The pipeline is the classic one:
 *   1. rotate every vertex of the model                 (3x3 matrix, Q14)
 *   2. throw away triangles facing away from the viewer (back-face cull)
 *   3. light each triangle by the angle to a lamp       (flat shading)
 *   4. project to the screen                            (perspective)
 *   5. fill the triangle, keeping the nearest pixel     (z-buffer)
 *
 * It renders at half resolution and doubles the pixels: a quarter of the
 * work and, with this much shading, you hardly see the difference.  F
 * switches to full resolution.
 *
 * Every processor core helps (api v34 cpu_parallel): the screen is cut into
 * horizontal bands and each core clears, rasterises and presents its own
 * bands, so 8 cores draw a frame about 8 times faster than one.
 *
 * Keys:  arrows rotate   + - zoom   1-5 model   space pause   w wireframe   f full res
 *        mouse drag rotates, wheel zooms   Esc quits
 */

#include "picoapp.h"

/* ---- fixed point trig: 256 steps in a full turn, results in Q14 ---- */
static const short SIN[256] = {
    0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590, 3981, 4370, 4756, 5139, 5520, 5897,
    6270, 6639, 7005, 7366, 7723, 8076, 8423, 8765, 9102, 9434, 9760, 10080, 10394, 10702, 11003, 11297,
    11585, 11866, 12140, 12406, 12665, 12916, 13160, 13395, 13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978,
    15137, 15286, 15426, 15557, 15679, 15791, 15893, 15986, 16069, 16143, 16207, 16261, 16305, 16340, 16364, 16379,
    16384, 16379, 16364, 16340, 16305, 16261, 16207, 16143, 16069, 15986, 15893, 15791, 15679, 15557, 15426, 15286,
    15137, 14978, 14811, 14635, 14449, 14256, 14053, 13842, 13623, 13395, 13160, 12916, 12665, 12406, 12140, 11866,
    11585, 11297, 11003, 10702, 10394, 10080, 9760, 9434, 9102, 8765, 8423, 8076, 7723, 7366, 7005, 6639,
    6270, 5897, 5520, 5139, 4756, 4370, 3981, 3590, 3196, 2801, 2404, 2006, 1606, 1205, 804, 402,
    0, -402, -804, -1205, -1606, -2006, -2404, -2801, -3196, -3590, -3981, -4370, -4756, -5139, -5520, -5897,
    -6270, -6639, -7005, -7366, -7723, -8076, -8423, -8765, -9102, -9434, -9760, -10080, -10394, -10702, -11003, -11297,
    -11585, -11866, -12140, -12406, -12665, -12916, -13160, -13395, -13623, -13842, -14053, -14256, -14449, -14635, -14811, -14978,
    -15137, -15286, -15426, -15557, -15679, -15791, -15893, -15986, -16069, -16143, -16207, -16261, -16305, -16340, -16364, -16379,
    -16384, -16379, -16364, -16340, -16305, -16261, -16207, -16143, -16069, -15986, -15893, -15791, -15679, -15557, -15426, -15286,
    -15137, -14978, -14811, -14635, -14449, -14256, -14053, -13842, -13623, -13395, -13160, -12916, -12665, -12406, -12140, -11866,
    -11585, -11297, -11003, -10702, -10394, -10080, -9760, -9434, -9102, -8765, -8423, -8076, -7723, -7366, -7005, -6639,
    -6270, -5897, -5520, -5139, -4756, -4370, -3981, -3590, -3196, -2801, -2404, -2006, -1606, -1205, -804, -402,
};
static int fsin(int a) { return SIN[a & 255]; }
static int fcos(int a) { return SIN[(a + 64) & 255]; }

/* Face-normal components are cross products of view-space edges and can
 * exceed 46340 in magnitude.  Their squares therefore do not fit in int.
 * Keeping the entire sum and root calculation unsigned/64-bit is required:
 * signed overflow here made optimised i386 builds spin before first present. */
static int normal_length(int x, int y, int z)
{
    unsigned long long v = (unsigned long long)((long long)x * x)
                         + (unsigned long long)((long long)y * y)
                         + (unsigned long long)((long long)z * z);
    unsigned long long r = 0, bit = 1ULL << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (int)r;
}

/* ---- the screen ---- */
#define PAL3D 216                    /* 5 hues x 8 shades live at 216..255, see menu.c */
static int W, H;                     /* what we render at (half the window)      */
static int PW, PH;                   /* what the window is                       */
static u8  *fb, *pres;
static short *zb;

/* ---- models ---- */
typedef struct { short x, y, z; } v3;
typedef struct { u8 a, b, c, hue; } tri;

#define MAXV 160
#define MAXT 320
static v3  mv[MAXV];
static tri mt[MAXT];
static int nv, nt;

static void add_v(int x, int y, int z) { mv[nv].x = (short)x; mv[nv].y = (short)y; mv[nv].z = (short)z; nv++; }
static void add_t(int a, int b, int c, int hue) { mt[nt].a = (u8)a; mt[nt].b = (u8)b; mt[nt].c = (u8)c; mt[nt].hue = (u8)hue; nt++; }

static void model_cube(void)
{
    nv = nt = 0;
    static const signed char c[8][3] = { {-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1} };
    for (int i = 0; i < 8; i++) add_v(c[i][0] * 150, c[i][1] * 150, c[i][2] * 150);
    static const u8 f[6][4] = { {0,1,2,3},{5,4,7,6},{4,0,3,7},{1,5,6,2},{4,5,1,0},{3,2,6,7} };
    for (int i = 0; i < 6; i++) { add_t(f[i][0], f[i][1], f[i][2], i % 4); add_t(f[i][0], f[i][2], f[i][3], i % 4); }
}

static void model_pyramid(void)
{
    nv = nt = 0;
    add_v(-170, 130, -170); add_v(170, 130, -170); add_v(170, 130, 170); add_v(-170, 130, 170); add_v(0, -190, 0);
    add_t(0, 1, 4, 0); add_t(1, 2, 4, 1); add_t(2, 3, 4, 2); add_t(3, 0, 4, 3);
    add_t(0, 3, 2, 4); add_t(0, 2, 1, 4);
}

static void model_gem(void)             /* an octahedron, squashed */
{
    nv = nt = 0;
    add_v(0, -220, 0); add_v(0, 220, 0); add_v(190, 0, 0); add_v(-190, 0, 0); add_v(0, 0, 190); add_v(0, 0, -190);
    add_t(0, 2, 4, 0); add_t(0, 4, 3, 1); add_t(0, 3, 5, 2); add_t(0, 5, 2, 3);
    add_t(1, 4, 2, 3); add_t(1, 3, 4, 2); add_t(1, 5, 3, 1); add_t(1, 2, 5, 0);
}

static void model_torus(void)
{
    nv = nt = 0;
    const int M = 12, N = 8, R = 150, r = 62;
    for (int i = 0; i < M; i++) {
        int a = i * 256 / M;
        for (int j = 0; j < N; j++) {
            int b = j * 256 / N;
            int ring = R + (r * fcos(b) >> 14);
            add_v(ring * fcos(a) >> 14, r * fsin(b) >> 14, ring * fsin(a) >> 14);
        }
    }
    for (int i = 0; i < M; i++)
        for (int j = 0; j < N; j++) {
            int i2 = (i + 1) % M, j2 = (j + 1) % N;
            int a = i * N + j, b = i2 * N + j, c = i2 * N + j2, d = i * N + j2;
            add_t(a, b, c, (i + j) % 4); add_t(a, c, d, (i + j) % 4);
        }
}

static void model_ball(void)            /* a faceted sphere: latitude bands */
{
    nv = nt = 0;
    const int M = 12, B = 5, R = 210;
    add_v(0, -R, 0);
    for (int k = 1; k <= B; k++) {
        int lat = -64 + k * 128 / (B + 1);
        for (int i = 0; i < M; i++) {
            int a = i * 256 / M;
            int ring = R * fcos(lat) >> 14;
            add_v(ring * fcos(a) >> 14, R * fsin(lat) >> 14, ring * fsin(a) >> 14);
        }
    }
    add_v(0, R, 0);
    int top = 0, bot = nv - 1;
    for (int i = 0; i < M; i++) add_t(top, 1 + (i + 1) % M, 1 + i, i & 3);
    for (int k = 0; k < B - 1; k++)
        for (int i = 0; i < M; i++) {
            int a = 1 + k * M + i, b = 1 + k * M + (i + 1) % M, c = 1 + (k + 1) * M + (i + 1) % M, d = 1 + (k + 1) * M + i;
            add_t(a, b, c, (i + k) & 3); add_t(a, c, d, (i + k) & 3);
        }
    for (int i = 0; i < M; i++) {
        int a = 1 + (B - 1) * M + i, b = 1 + (B - 1) * M + (i + 1) % M;
        add_t(a, b, bot, (i + B) & 3);
    }
}

/* ---- drawing ---- */
static void put(int x, int y, int c) { if ((unsigned)x < (unsigned)W && (unsigned)y < (unsigned)H) fb[y * W + x] = (u8)c; }

static void line(int x0, int y0, int x1, int y1, int c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (int n = 0; n < 2000; n++) {
        put(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

#pragma GCC push_options
#pragma GCC optimize ("O2")
/* floor(n/d) and ceil(n/d) for d > 0 */
static inline int fdiv_(int n, int d) { int q = n / d; return (n % d != 0 && n < 0) ? q - 1 : q; }
static inline int cdiv_(int n, int d) { int q = n / d; return (n % d != 0 && n > 0) ? q + 1 : q; }

/* word-wide fills: the frame and depth buffers are cleared every frame */
static void fill8(u8 *p, int n, int v)
{
    while (n > 0 && ((unsigned)(size_t)p & 3)) { *p++ = (u8)v; n--; }
    unsigned w = (unsigned)(v & 255) * 0x01010101u; int q = n >> 2;
    __asm__ volatile("cld; rep stosl" : "+D"(p), "+c"(q) : "a"(w) : "memory");
    for (n &= 3; n > 0; n--) *p++ = (u8)v;
}
static void fill16(short *p, int n, int v)
{
    if (n > 0 && ((unsigned)(size_t)p & 2)) { *p++ = (short)v; n--; }
    unsigned w = ((unsigned)v & 0xFFFFu) * 0x10001u; int q = n >> 1;
    __asm__ volatile("cld; rep stosl" : "+D"(p), "+c"(q) : "a"(w) : "memory");
    if (n & 1) *p = (short)v;
}

static void fill_tri(int ax, int ay, int az, int bx, int by, int bz, int cx, int cy, int cz, int col, int ylo, int yhi)
{
    int area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area <= 0) return;
    int minx = ax < bx ? ax : bx; if (cx < minx) minx = cx;
    int maxx = ax > bx ? ax : bx; if (cx > maxx) maxx = cx;
    int miny = ay < by ? ay : by; if (cy < miny) miny = cy;
    int maxy = ay > by ? ay : by; if (cy > maxy) maxy = cy;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > W - 1) maxx = W - 1;
    if (maxy > H - 1) maxy = H - 1;
    if (miny < ylo) miny = ylo;
    if (maxy > yhi) maxy = yhi;
    if (minx > maxx || miny > maxy) return;

    /* depth is a plane over the screen: z = az + dzdx*(x-ax) + dzdy*(y-ay), Q10 */
    int dzdx = ((bz - az) * (cy - ay) - (cz - az) * (by - ay)) * 1024 / area;
    int dzdy = ((cz - az) * (bx - ax) - (bz - az) * (cx - ax)) * 1024 / area;

    /* edge functions: >= 0 on the inside */
    int e0x = -(cy - by), e0y = (cx - bx);         /* edge b->c */
    int e1x = -(ay - cy), e1y = (ax - cx);         /* edge c->a */
    int e2x = -(by - ay), e2y = (bx - ax);         /* edge a->b */

    /* Per row, solve the three edge inequalities for the first and last
     * covered pixel instead of testing every pixel of the bounding box
     * (same pixels, bit for bit; about half the work on big triangles). */
    for (int y = miny; y <= maxy; y++) {
        int e0 = e0x * (minx - bx) + e0y * (y - by);
        int e1 = e1x * (minx - cx) + e1y * (y - cy);
        int e2 = e2x * (minx - ax) + e2y * (y - ay);
        int lo = 0, hi = maxx - minx;
        if (e0x > 0) { int t = cdiv_(-e0, e0x); if (t > lo) lo = t; } else if (e0x < 0) { int t = fdiv_(e0, -e0x); if (t < hi) hi = t; } else if (e0 < 0) continue;
        if (e1x > 0) { int t = cdiv_(-e1, e1x); if (t > lo) lo = t; } else if (e1x < 0) { int t = fdiv_(e1, -e1x); if (t < hi) hi = t; } else if (e1 < 0) continue;
        if (e2x > 0) { int t = cdiv_(-e2, e2x); if (t > lo) lo = t; } else if (e2x < 0) { int t = fdiv_(e2, -e2x); if (t < hi) hi = t; } else if (e2 < 0) continue;
        if (lo > hi) continue;
        int z = az * 1024 + dzdx * (minx + lo - ax) + dzdy * (y - ay);
        u8 *row = fb + y * W + minx + lo;
        short *zr = zb + y * W + minx + lo;
        for (int n = hi - lo + 1; n > 0; n--, row++, zr++, z += dzdx) {
            int zz = z >> 4;
            if (zz < *zr) { *zr = (short)zz; *row = (u8)col; }
        }
    }
}

#pragma GCC pop_options
/* ---- the scene ---- */
static int rot[3][3];                 /* Q14 */
static int px[MAXV], py[MAXV], pz[MAXV];
static int rx_[MAXV], ry_[MAXV], rz_[MAXV];

static void make_matrix(int ax, int ay, int az)
{
    int sx = fsin(ax), cx = fcos(ax), sy = fsin(ay), cy = fcos(ay), sz = fsin(az), cz = fcos(az);
    /* R = Rz * Ry * Rx */
    rot[0][0] = (cz * cy) >> 14;
    rot[0][1] = ((cz * sy >> 14) * sx - sz * cx) >> 14;
    rot[0][2] = ((cz * sy >> 14) * cx + sz * sx) >> 14;
    rot[1][0] = (sz * cy) >> 14;
    rot[1][1] = ((sz * sy >> 14) * sx + cz * cx) >> 14;
    rot[1][2] = ((sz * sy >> 14) * cx - cz * sx) >> 14;
    rot[2][0] = -sy;
    rot[2][1] = (cy * sx) >> 14;
    rot[2][2] = (cy * cx) >> 14;
}

static int wire, full, cores = 1;
static int tcol[MAXT];                 /* colour per triangle, 0 = not drawn */

__attribute__((optimize("O2"))) static void present_rows(int y0, int y1)
{
    if (full) return;                  /* fb is the window itself */
    for (int y = y0; y < y1; y++) {
        const u8 *s = fb + y * W;
        unsigned short *d0 = (unsigned short *)(pres + (2 * y) * PW), *d1 = (unsigned short *)((u8 *)d0 + PW);
        for (int x = 0; x < W; x++) {
            unsigned short v = (unsigned short)(s[x] * 0x0101);     /* the pixel twice, sideways */
            d0[x] = v; d1[x] = v;
        }
    }
}

/* one horizontal band, on whichever core picked it up: pure computation */
__attribute__((optimize("O2"))) static void band_job(void *arg, int part, int parts)
{
    (void)arg;
    int y0 = H * part / parts, y1 = H * (part + 1) / parts;
    fill8(fb + y0 * W, (y1 - y0) * W, 0);
    fill16(zb + y0 * W, (y1 - y0) * W, 0x7FFF);
    int fy = H * 5 / 6;
    if (fy >= y0 && fy < y1) for (int x = 0; x < W; x++) fb[fy * W + x] = 8;
    for (int t = 0; t < nt; t++) {
        if (!tcol[t]) continue;
        int a = mt[t].a, b = mt[t].b, c = mt[t].c;
        fill_tri(px[a], py[a], pz[a], px[b], py[b], pz[b], px[c], py[c], pz[c], tcol[t], y0, y1 - 1);
    }
    present_rows(y0, y1);
}

static void render(int dist)
{
    int focal = H * 5 / 4;
    for (int i = 0; i < nv; i++) {
        int x = mv[i].x, y = mv[i].y, z = mv[i].z;
        rx_[i] = (rot[0][0] * x + rot[0][1] * y + rot[0][2] * z) >> 14;
        ry_[i] = (rot[1][0] * x + rot[1][1] * y + rot[1][2] * z) >> 14;
        rz_[i] = ((rot[2][0] * x + rot[2][1] * y + rot[2][2] * z) >> 14) + dist;
        if (rz_[i] < 40) rz_[i] = 40;
        px[i] = W / 2 + rx_[i] * focal / rz_[i];
        py[i] = H / 2 + ry_[i] * focal / rz_[i];
        pz[i] = rz_[i] >> 2;                      /* depth, 0..1023 */
        if (pz[i] > 1023) pz[i] = 1023;
    }

    /* lamp: up, left and towards the viewer (Q14 unit vector) */
    const int Lx = -6000, Ly = -9000, Lz = -11500;

    for (int t = 0; t < nt; t++) {
        int a = mt[t].a, b = mt[t].b, c = mt[t].c;
        tcol[t] = 0;
        /* screen-space winding decides visibility */
        int area = (px[b] - px[a]) * (py[c] - py[a]) - (py[b] - py[a]) * (px[c] - px[a]);
        if (area <= 0 && !wire) continue;

        /* face normal in view space, normalised */
        int ux = rx_[b] - rx_[a], uy = ry_[b] - ry_[a], uz = rz_[b] - rz_[a];
        int vx = rx_[c] - rx_[a], vy = ry_[c] - ry_[a], vz = rz_[c] - rz_[a];
        int nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        int len = normal_length(nx, ny, nz);
        if (!len) len = 1;
        /* nx..nz can reach ~1e8 for big faces: scale before the dot product */
        int d = -((nx * 8 / len) * Lx + (ny * 8 / len) * Ly + (nz * 8 / len) * Lz) / 8;  /* Q14, -1..1 */
        int shade = 3 + (d > 0 ? d * 4 / 16384 : 0);
        if (shade > 7) shade = 7;
        tcol[t] = PAL3D + mt[t].hue * 8 + shade;
    }

    if (wire) {                        /* lines: one core, it is cheap */
        for (int i = 0; i < W * H; i++) { fb[i] = 0; zb[i] = 0x7FFF; }
        for (int x = 0; x < W; x++) put(x, H * 5 / 6, 8);
        for (int t = 0; t < nt; t++) {
            if (!tcol[t]) continue;
            int a = mt[t].a, b = mt[t].b, c = mt[t].c;
            line(px[a], py[a], px[b], py[b], 10);
            line(px[b], py[b], px[c], py[c], 10);
            line(px[c], py[c], px[a], py[a], 10);
        }
        present_rows(0, H);
        return;
    }
    int bands = H / 8 < 64 ? H / 8 : 64;
    if (bands < 1) bands = 1;
    if (api->version >= 34 && api->cpu_parallel)
        cores = api->cpu_parallel(band_job, 0, bands);
    else {
        for (int i = 0; i < bands; i++) band_job(0, i, bands);
        cores = 1;
    }
}

static void present(void)
{
    api->blit_rect(full ? fb : pres, PW, PH, 0, 0, PW, PH);
}

static void set_palette(void)
{
    static u8 pal[768];
    static const u8 cga[16][3] = {
        {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},{170,85,0},{170,170,170},
        {85,85,85},{85,85,255},{85,255,85},{85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255} };
    static const u8 hue[5][3] = { {255,70,60},{70,220,90},{70,130,255},{255,210,60},{230,230,245} };
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++) pal[i * 3 + k] = cga[i][k];
    for (int h = 0; h < 5; h++)
        for (int s = 0; s < 8; s++)
            for (int k = 0; k < 3; k++)
                pal[(PAL3D + h * 8 + s) * 3 + k] = (u8)(hue[h][k] * (30 + s * 100 / 7) / 130);
    api->setpal(pal);                /* a window ignores this; the desktop has these colours already */
}

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    api->gfx_mode(1);
    api->gfx_size(&PW, &PH);
    PW &= ~1; PH &= ~1;
    W = PW / 2; H = PH / 2;
    fb   = (u8 *)api->malloc((size_t)PW * (size_t)PH);
    zb   = (short *)api->malloc((size_t)PW * (size_t)PH * 2);
    pres = (u8 *)api->malloc((size_t)PW * (size_t)PH);
    if (!fb || !zb || !pres) { api->gfx_mode(0); api->puts("gl3d: out of memory\n"); return 1; }
    set_palette();

    int which = 0, ax = 20, ay = 0, az = 0, dist = 800, pause = 0;
    int lmx = 0, lmy = 0, lmb = 0;
    model_cube();
    u32 t0 = api->ms(), frames = 0, fps = 0;
    char hud[80];

    for (;;) {
        /* Rebuild the render buffers for the new client size without
         * resetting the model, game, or other application state. */
        int nw, nh;
        api->gfx_size(&nw, &nh); nw &= ~1; nh &= ~1;
        if (nw != PW || nh != PH) {
            int rw = full ? nw : nw / 2, rh = full ? nh : nh / 2;
            u8 *nf = (u8 *)api->malloc((size_t)nw * nh);
            short *nz = (short *)api->malloc((size_t)nw * nh * 2);
            u8 *np = (u8 *)api->malloc((size_t)nw * nh);
            if (nf && nz && np) {
                api->free(fb); api->free(zb); api->free(pres);
                fb = nf; zb = nz; pres = np; PW = nw; PH = nh; W = rw; H = rh;
            } else { if (nf) api->free(nf); if (nz) api->free(nz); if (np) api->free(np); }
        }
        int k;
        while ((k = api->poll())) {
            if (k == 27 || k == 'q') goto out;
            if (k == KEY_LEFT)  ay -= 6;
            if (k == KEY_RIGHT) ay += 6;
            if (k == KEY_UP)    ax -= 6;
            if (k == KEY_DOWN)  ax += 6;
            if (k == '+' || k == '=') dist -= 60;
            if (k == '-') dist += 60;
            if (k == ' ') pause = !pause;
            if (k == 'w') wire = !wire;
            if (k == 'f') { full = !full; W = full ? PW : PW / 2; H = full ? PH : PH / 2; }
            if (k >= '1' && k <= '5') {
                which = k - '1';
                (which == 0 ? model_cube : which == 1 ? model_pyramid : which == 2 ? model_gem :
                 which == 3 ? model_torus : model_ball)();
            }
        }
        int mx, my, mb, wh = api->mouse_wheel();
        if (api->mouse_px(&mx, &my, &mb)) {
            if (mb && lmb) { ay += (mx - lmx) / 2; ax += (my - lmy) / 2; pause = 1; }
            lmx = mx; lmy = my; lmb = mb;
        }
        dist -= wh * 40;
        if (dist < 350) dist = 350;
        if (dist > 2200) dist = 2200;

        if (!pause) { ay += 2; ax += 1; }
        {   /* paused and nothing touched: the picture is already on screen */
            static int ox = -9999, oy_, od, ow, ofull, osize;
            int same = pause && ax == ox && ay == oy_ && dist == od && wire == ow && full == ofull && PW * PH == osize;
            ox = ax; oy_ = ay; od = dist; ow = wire; ofull = full; osize = PW * PH;
            if (same) { api->sleep(16); continue; }
        }
        make_matrix(ax, ay, az);
        render(dist);
        present();

        frames++;
        if (api->ms() - t0 >= 1000) { fps = frames; frames = 0; t0 = api->ms(); }
        hud[0] = 0;
        {
            char n[12]; int at = 0;
            const char *s = "3D CPU  fps ";
            while (*s) hud[at++] = *s++;
            app_itoa((int)fps, n); for (int i = 0; n[i]; i++) hud[at++] = n[i];
            s = "  tris ";
            while (*s) hud[at++] = *s++;
            app_itoa(nt, n); for (int i = 0; n[i]; i++) hud[at++] = n[i];
            s = "  cores ";
            while (*s) hud[at++] = *s++;
            app_itoa(cores, n); for (int i = 0; n[i]; i++) hud[at++] = n[i];
            s = full ? "  full res" : "  half res";
            while (*s) hud[at++] = *s++;
            hud[at] = 0;
        }
        api->text(6, 4, hud, 15, 0);
        api->text(6, PH - 20, "arrows/mouse rotate  + - zoom  1-5 model  w wire  f full res  space pause", 7, 0);
        api->sleep(1);
    }
out:
    api->free(fb); api->free(zb); api->free(pres);
    api->gfx_mode(0);
    return 0;
}
