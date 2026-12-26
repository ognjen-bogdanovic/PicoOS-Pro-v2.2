/* Host execution of the real Pico Drive physics and software-3D renderer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"
static picoapi_t fake;
picoapi_t *api = &fake;
static int blits, beeps;
static int host_blit(const u8 *f, int fw, int fh, int x, int y, int w, int h)
{ (void)f;(void)fw;(void)fh;(void)x;(void)y;(void)w;(void)h; blits++; return 1; }
static void host_beep(u32 hz, u32 ms) { (void)hz; (void)ms; beeps++; }
#include "../../apps/drive.c"
static void require(int cond, const char *what)
{ if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); } }
int main(void)
{
    fake.blit_rect = host_blit; fake.beep = host_beep;
    PW = 640; PH = 480; W = 320; H = 240;
    fb = calloc((size_t)W * H, 1); zb = calloc((size_t)W * H, sizeof *zb);
    pres = calloc((size_t)PW * PH, 1);
    require(fb && zb && pres, "host buffers");
    require(SCAN_UP == 0x148 && SCAN_DOWN == 0x150 &&
            SCAN_LEFT == 0x14b && SCAN_RIGHT == 0x14d,
            "held arrows use E0 set-1 scancodes, not queued KEY_* values");
    require(fsin(0) == 0 && fsin(64) == 16384 && fsin(128) == 0 && fsin(192) == -16384,
            "fixed-point sine quadrants");
    for (int z = -10000; z < 10000; z += 37) require(iabs(road_center(z)) <= 345, "road centre bounds");
    reset_game();
    require(distance_mm == 0 && speed == 0 && car_x == road_center(0), "clean game reset");
    render_game();
    int colours[16] = {0}, nonblack = 0;
    for (int i = 0; i < W * H; i++) { if (fb[i]) nonblack++; if (fb[i] < 16) colours[fb[i]]++; }
    printf("drive pixels: nonblack=%d road=%d white=%d sky=%d grass=%d\n",
           nonblack, colours[7] + colours[8], colours[15], colours[9], colours[2] + colours[10]);
    require(nonblack > W * H * 3 / 4 && colours[7] + colours[8] > 4000 && colours[15] > 50,
            "real road, grass, sky and lane pixels");
    present(); require(blits == 1, "one complete game present");
    for (int y = 0; y < PH; y += 2) for (int x = 0; x < PW; x += 2) {
        u8 v = pres[y * PW + x];
        require(pres[y * PW + x + 1] == v && pres[(y + 1) * PW + x] == v &&
                pres[(y + 1) * PW + x + 1] == v, "2x2 game presentation");
    }
    puts("ok: projected road/scenery, fixed-point curve and 2x2 presentation");

    reset_game();
    for (int i = 0; i < 20; i++) game_step(50, 1, 0, 0, 0);
    require(speed >= 400 && speed <= 450 && distance_mm >= 150 && distance_mm <= 250,
            "accelerate integrates speed and distance");
    int old_x = car_x;
    for (int i = 0; i < 10; i++) game_step(50, 1, 0, 0, 1);
    require(car_x > old_x + 50, "right steering changes world position");
    car_x = road_center(distance_mm) + 1000; speed = 500;
    game_step(50, 0, 0, 0, 0);
    require(speed < 470, "off-road drag slows the car");
    puts("ok: acceleration, distance, steering and off-road physics");

    reset_game(); distance_mm = previous_distance = 590; speed = 600; car_x = obstacle_x(0);
    game_step(50, 0, 0, 0, 0);
    require(crashes == 1 && last_crash_car == 0 && speed < 250 && beeps == 1,
            "real obstacle crossing collision and speed loss");
    int saved_distance = distance_mm, saved_speed = speed; paused = 1;
    game_step(50, 1, 0, 1, 1);
    require(distance_mm == saved_distance && speed == saved_speed, "pause freezes physics");
    puts("ok: obstacle collision, crash feedback and pause");

    W = H = 20; memset(fb, 0, W * H); for (int i = 0; i < W * H; i++) zb[i] = 0x7fff;
    fill_tri(2,2,100,18,2,100,2,18,100,12);
    fill_tri(2,2,200,18,2,200,2,18,200,14);
    require(fb[5 * W + 5] == 12, "farther triangle rejected");
    fill_tri(2,2,50,18,2,50,2,18,50,15);
    require(fb[5 * W + 5] == 15, "nearer triangle accepted");
    puts("ok: game z-buffer accepts nearer and rejects farther geometry");
    free(fb); free(zb); free(pres);
    puts("PASS: Pico Drive physics, collision, software 3D and presentation");
    return 0;
}
