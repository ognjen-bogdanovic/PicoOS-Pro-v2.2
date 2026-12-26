/* drive.c -- Pico Drive, a small playable software-3D driving game.
 *
 * Integer perspective projection, triangles and a z-buffer; no GPU or
 * hardware acceleration is claimed.  The same code runs in a desktop window
 * or full screen.  Up/Down accelerate/brake, Left/Right steer, R resets,
 * P pauses and Esc returns to the desktop.
 */
#include "picoapp.h"

#define PAL3D 216
#define ROAD_WIDTH 300
#define CAMERA_BACK 300
#define CAMERA_HEIGHT 190
#define SEGMENT 170
#define ROAD_SEGMENTS 24
#define MAX_SPEED 1200

/* keydown() takes set-1 scancodes, not the KEY_* values returned by poll(). */
#define SCAN_UP    (0x100 | 0x48)
#define SCAN_DOWN  (0x100 | 0x50)
#define SCAN_LEFT  (0x100 | 0x4b)
#define SCAN_RIGHT (0x100 | 0x4d)

static int W, H, PW, PH;
static u8 *fb, *pres;
static short *zb;
static int distance_mm, car_x, speed, crashes, paused, crash_flash;
static int previous_distance, last_crash_car = -1;
static int paint_only;
static u32 elapsed_ms;

/* 33 samples plus linear interpolation: fixed-point sine, Q14. */
static const short SN[33] = {
    0, 3196, 6270, 9102, 11585, 13623, 15137, 16069,
    16384, 16069, 15137, 13623, 11585, 9102, 6270, 3196,
    0, -3196, -6270, -9102, -11585, -13623, -15137, -16069,
    -16384, -16069, -15137, -13623, -11585, -9102, -6270, -3196,
    0
};
static int fsin(int a)
{
    a &= 255; int i = a >> 3, f = a & 7;
    int next = i == 32 ? 0 : SN[i + 1];
    return SN[i] + (next - SN[i]) * f / 8;
}
static int road_center(int z)
{
    return fsin((z / 16) & 255) * 260 / 16384 +
           fsin((z / 7 + 47) & 255) * 85 / 16384;
}
static int iabs(int v) { return v < 0 ? -v : v; }
static u32 hash32(u32 v) { v ^= v >> 16; v *= 0x7feb352d; v ^= v >> 15; return v; }

static void rect(int x, int y, int w, int h, int c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) fb[(y + yy) * W + x + xx] = (u8)c;
}

static void fill_tri(int ax, int ay, int az, int bx, int by, int bz,
                     int cx, int cy, int cz, int col)
{
    int area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area < 0) {
        int x = bx, y = by, z = bz; bx = cx; by = cy; bz = cz;
        cx = x; cy = y; cz = z; area = -area;
    }
    if (!area) return;
    int minx = ax < bx ? ax : bx; if (cx < minx) minx = cx;
    int maxx = ax > bx ? ax : bx; if (cx > maxx) maxx = cx;
    int miny = ay < by ? ay : by; if (cy < miny) miny = cy;
    int maxy = ay > by ? ay : by; if (cy > maxy) maxy = cy;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > W - 1) maxx = W - 1;
    if (maxy > H - 1) maxy = H - 1;
    if (minx > maxx || miny > maxy) return;
    int dzdx = ((bz - az) * (cy - ay) - (cz - az) * (by - ay)) * 64 / area;
    int dzdy = ((cz - az) * (bx - ax) - (bz - az) * (cx - ax)) * 64 / area;
    int e0x = -(cy - by), e0y = cx - bx;
    int e1x = -(ay - cy), e1y = ax - cx;
    int e2x = -(by - ay), e2y = bx - ax;
    for (int y = miny; y <= maxy; y++) {
        int e0 = e0x * (minx - bx) + e0y * (y - by);
        int e1 = e1x * (minx - cx) + e1y * (y - cy);
        int e2 = e2x * (minx - ax) + e2y * (y - ay);
        int z = az * 64 + dzdx * (minx - ax) + dzdy * (y - ay);
        u8 *row = fb + y * W; short *zr = zb + y * W;
        for (int x = minx; x <= maxx; x++) {
            if ((e0 | e1 | e2) >= 0) {
                int zz = z >> 6;
                if (paint_only) row[x] = (u8)col;
                else if (zz < zr[x]) { zr[x] = (short)zz; row[x] = (u8)col; }
            }
            e0 += e0x; e1 += e1x; e2 += e2x; z += dzdx;
        }
    }
}

typedef struct { int x, y, z; } point_t;
static point_t project(int x, int y, int z)
{
    point_t p; int rz = z - (distance_mm - CAMERA_BACK);
    int focal = H * 5 / 4;
    if (rz < 40) rz = 40;
    p.x = W / 2 + (x - car_x) * focal / rz;
    p.y = H * 38 / 100 + (y + CAMERA_HEIGHT) * focal / rz;
    if (p.x < -8192) p.x = -8192; else if (p.x > 8191) p.x = 8191;
    if (p.y < -8192) p.y = -8192; else if (p.y > 8191) p.y = 8191;
    p.z = rz > 32000 ? 32000 : rz;
    return p;
}
static void quad(point_t a, point_t b, point_t c, point_t d, int col)
{
    fill_tri(a.x,a.y,a.z,b.x,b.y,b.z,c.x,c.y,c.z,col);
    fill_tri(a.x,a.y,a.z,c.x,c.y,c.z,d.x,d.y,d.z,col);
}
static void road_quad(int x0, int z0, int x1, int z1, int width, int col)
{
    quad(project(x0-width,0,z0), project(x0+width,0,z0),
         project(x1+width,0,z1), project(x1-width,0,z1), col);
}

static const u8 box_faces[6][4] = {
    {0,1,2,3}, {4,5,6,7}, {0,4,5,1}, {3,2,6,7}, {0,3,7,4}, {1,5,6,2}
};
static void draw_box(int x, int y, int z, int sx, int sy, int sz, int col)
{
    point_t p[8];
    for (int i = 0; i < 8; i++) {
        int px = x + ((i & 1) ? sx / 2 : -sx / 2);
        int py = y + ((i & 2) ? sy / 2 : -sy / 2);
        int pz = z + ((i & 4) ? sz / 2 : -sz / 2);
        p[i] = project(px, py, pz);
        if (pz - (distance_mm - CAMERA_BACK) < 40) return;
    }
    for (int i = 0; i < 6; i++) {
        int shade = i == 1 ? 2 : i < 4 ? 1 : 0;
        int c = col;
        if (col >= PAL3D) c = col - 2 + shade;
        else if (col == 12 && shade == 0) c = 4;
        else if (col == 14 && shade == 0) c = 6;
        else if (col == 10 && shade == 0) c = 2;
        quad(p[box_faces[i][0]], p[box_faces[i][1]],
             p[box_faces[i][2]], p[box_faces[i][3]], c);
    }
}
static void draw_car(int x, int z, int body, int player)
{
    draw_box(x, -28, z, 132, 48, 164, body);
    draw_box(x, -66, z + 4, 100, 42, 88, 11);
    draw_box(x, -88, z + 4, 92, 8, 80, body);
    for (int side = -1; side <= 1; side += 2)
        for (int end = -1; end <= 1; end += 2)
            draw_box(x + side * 67, -13, z + end * 51, 18, 32, 38, 0);
    if (player) {
        draw_box(x - 37, -27, z - 84, 24, 15, 4, 12);
        draw_box(x + 37, -27, z - 84, 24, 15, 4, 12);
    }
}
static void draw_tree(int x, int z, int size)
{
    draw_box(x, -size / 4, z, size / 5, size / 2, size / 5, 6);
    draw_box(x, -size * 3 / 4, z, size, size, size, 10);
    draw_box(x, -size * 5 / 4, z, size * 3 / 4, size / 2, size * 3 / 4, 2);
}

static int obstacle_x(int index)
{
    u32 h = hash32((u32)index + 17);
    int lane = (int)(h % 3) - 1;
    int z = index * 900 + 600;
    return road_center(z) + lane * 165;
}
static void reset_game(void)
{
    distance_mm = previous_distance = 0; car_x = road_center(0);
    speed = crashes = crash_flash = 0; paused = 0; last_crash_car = -1; elapsed_ms = 0;
}
static void game_step(int dt, int up, int down, int left, int right)
{
    if (dt < 0) dt = 0; else if (dt > 50) dt = 50;
    if (!dt || paused) return;
    elapsed_ms += (u32)dt;
    if (crash_flash > 0) crash_flash -= dt;
    previous_distance = distance_mm;
    int acceleration = up ? 430 : -115;
    if (down) acceleration = -720;
    speed += acceleration * dt / 1000;
    if (speed < 0) speed = 0; else if (speed > MAX_SPEED) speed = MAX_SPEED;
    int steer = (right ? 1 : 0) - (left ? 1 : 0);
    car_x += steer * (105 + speed / 3) * dt / 1000;
    int off = iabs(car_x - road_center(distance_mm));
    if (off > ROAD_WIDTH - 35) speed -= 610 * dt / 1000;
    if (speed < 0) speed = 0;
    distance_mm += speed * dt / 1000;
    int first = previous_distance / 900 - 1, last = distance_mm / 900 + 1;
    for (int i = first; i <= last; i++) {
        if (i < 0 || i == last_crash_car) continue;
        int z = i * 900 + 600;
        if (previous_distance <= z && distance_mm >= z &&
            iabs(car_x - obstacle_x(i)) < 105) {
            crashes++; last_crash_car = i; speed /= 3; crash_flash = 550;
            api->beep(95, 70);
        }
    }
}

static void render_game(void)
{
    for (int i = 0; i < W * H; i++) { fb[i] = 0; zb[i] = 0x7fff; }
    int horizon = H * 38 / 100;
    rect(0, 0, W, horizon, 9); rect(0, horizon, W, H - horizon, 2);
    rect(0, horizon - 5, W, 5, 1);
    /* Blocky clouds and a sun give the road a readable horizon. */
    rect(W * 3 / 4 - 9, 12, 18, 18, 14);
    for (int i = 0; i < 3; i++) {
        int x = (i * W / 3 + 20) % (W - 60);
        rect(x, 18 + i * 9, 42, 6, 15); rect(x + 8, 14 + i * 9, 24, 5, 15);
    }
    /* Painter order plus per-pixel depth: distant verge first, near road last. */
    int base = (distance_mm - 120) / SEGMENT;
    paint_only = 1;
    for (int i = ROAD_SEGMENTS - 1; i >= 0; i--) {
        int segment = base + i;
        int z0 = segment * SEGMENT, z1 = z0 + SEGMENT;
        int c0 = road_center(z0), c1 = road_center(z1);
        road_quad(c0,z0,c1,z1,ROAD_WIDTH + 54,(segment & 1) ? 10 : 2);
        road_quad(c0,z0,c1,z1,ROAD_WIDTH + 18,(segment & 1) ? 15 : 12);
        road_quad(c0,z0,c1,z1,ROAD_WIDTH,(segment & 1) ? 8 : 7);
        if (!(segment & 1)) road_quad(c0,z0,c1,z1,10,15);
        road_quad(c0 - ROAD_WIDTH + 12,z0,c1 - ROAD_WIDTH + 12,z1,4,14);
        road_quad(c0 + ROAD_WIDTH - 12,z0,c1 + ROAD_WIDTH - 12,z1,4,14);
    }
    paint_only = 0;
    for (int i = 0; i < W * H; i++) zb[i] = 0x7fff;
    int tree_base = distance_mm / 600;
    for (int i = 12; i >= 0; i--) {
        int index = tree_base + i; u32 h = hash32((u32)index + 3);
        int z = index * 600 + 300 + (int)(h % 220);
        if (z < distance_mm - 100) continue;
        int side = (h & 256) ? 1 : -1;
        int x = road_center(z) + side * (450 + (int)((h >> 9) % 240));
        draw_tree(x, z, 100 + (int)((h >> 20) % 70));
    }
    int obstacle_base = distance_mm / 900;
    for (int i = 8; i >= 0; i--) {
        int index = obstacle_base + i; if (index < 0) continue;
        int z = index * 900 + 600;
        if (z < distance_mm - 100) continue;
        draw_car(obstacle_x(index), z, (index & 1) ? 14 : 12, 0);
    }
    draw_car(car_x, distance_mm + 20, crash_flash > 0 && (crash_flash & 64) ? 15 : 12, 1);
}

static void present(void)
{
    for (int y = 0; y < H; y++) {
        const u8 *s = fb + y * W;
        u8 *d0 = pres + (2 * y) * PW, *d1 = d0 + PW;
        for (int x = 0; x < W; x++) {
            u8 v = s[x]; d0[2*x] = d0[2*x+1] = d1[2*x] = d1[2*x+1] = v;
        }
    }
    api->blit_rect(pres, PW, PH, 0, 0, PW, PH);
}
static void set_palette(void)
{
    static u8 pal[768];
    static const u8 cga[16][3] = {
        {0,0,0},{0,0,170},{0,150,0},{0,170,170},{170,0,0},{170,0,170},{150,85,20},{170,170,170},
        {70,70,70},{70,160,255},{70,230,90},{70,220,255},{255,75,65},{255,85,255},{255,220,55},{255,255,255} };
    static const u8 hue[5][3] = { {255,70,60},{70,220,90},{70,130,255},{255,210,60},{230,230,245} };
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++) pal[i*3+k] = cga[i][k];
    for (int h = 0; h < 5; h++) for (int s = 0; s < 8; s++) for (int k = 0; k < 3; k++)
        pal[(PAL3D+h*8+s)*3+k] = (u8)(hue[h][k]*(30+s*100/7)/130);
    api->setpal(pal);
}
static void text_number(char *out, const char *label, int value)
{
    int at = 0; while (*label) out[at++] = *label++;
    char n[16]; app_itoa(value, n); for (int i = 0; n[i]; i++) out[at++] = n[i];
    out[at] = 0;
}

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;
    api->gfx_mode(1); api->gfx_size(&PW, &PH); PW &= ~1; PH &= ~1;
    W = PW / 2; H = PH / 2;
    fb = (u8 *)api->malloc((size_t)W * H);
    zb = (short *)api->malloc((size_t)W * H * 2);
    pres = (u8 *)api->malloc((size_t)PW * PH);
    if (!fb || !zb || !pres) { api->gfx_mode(0); api->puts("Pico Drive: out of memory\n"); return 1; }
    set_palette(); reset_game();
    u32 last = api->ms(), fps_time = last, fps = 0; int frames = 0;
    for (;;) {
        /* Rebuild the render buffers for the new client size without
         * resetting the model, game, or other application state. */
        int nw, nh;
        api->gfx_size(&nw, &nh); nw &= ~1; nh &= ~1;
        if (nw != PW || nh != PH) {
            int rw = nw / 2, rh = nh / 2;
            u8 *nf = (u8 *)api->malloc((size_t)rw * rh);
            short *nz = (short *)api->malloc((size_t)rw * rh * 2);
            u8 *np = (u8 *)api->malloc((size_t)nw * nh);
            if (nf && nz && np) {
                api->free(fb); api->free(zb); api->free(pres);
                fb = nf; zb = nz; pres = np; PW = nw; PH = nh; W = rw; H = rh;
            } else { if (nf) api->free(nf); if (nz) api->free(nz); if (np) api->free(np); }
        }
        int k; while ((k = api->poll())) {
            if (k == 27 || k == 'q') goto out;
            if (k == 'r' || k == 'R') reset_game();
            if (k == 'p' || k == 'P' || k == ' ') paused = !paused;
        }
        u32 now = api->ms(); int dt = (int)(now - last); last = now;
        game_step(dt, api->keydown(SCAN_UP), api->keydown(SCAN_DOWN),
                  api->keydown(SCAN_LEFT), api->keydown(SCAN_RIGHT));
        render_game(); present(); frames++;
        if (now - fps_time >= 1000) { fps = frames * 1000 / (now - fps_time); frames = 0; fps_time = now; }
        char hud[80], part[40];
        text_number(hud, "PICO DRIVE  ", speed * 9 / 25);
        int at = 0; while (hud[at]) at++; const char *kmh = " km/h  "; while (*kmh) hud[at++] = *kmh++;
        text_number(part, "DIST ", distance_mm / 10); for (int i = 0; part[i]; i++) hud[at++] = part[i];
        hud[at++] = 'm'; hud[at] = 0;
        api->text(6, 4, hud, crash_flash > 0 ? 12 : 15, 0);
        text_number(part, "SCORE ", distance_mm / 10 - crashes * 50); api->text(6, 20, part, 14, 0);
        text_number(part, "CRASHES ", crashes); api->text(6, 36, part, 12, 0);
        text_number(part, "CPU 3D  FPS ", (int)fps); api->text(PW - 150, 4, part, 15, 0);
        if (paused) api->text(PW / 2 - 45, PH / 2 - 10, "PAUSED", 14, 0);
        else if (iabs(car_x - road_center(distance_mm)) > ROAD_WIDTH - 35)
            api->text(PW / 2 - 60, PH - 42, "OFF ROAD - SLOW", 14, 0);
        api->text(6, PH - 20, "Up/Down accelerate/brake  Left/Right steer  R reset  P pause  Esc quit", 15, 0);
        api->sleep(1);
    }
out:
    api->free(fb); api->free(zb); api->free(pres); api->gfx_mode(0); return 0;
}
