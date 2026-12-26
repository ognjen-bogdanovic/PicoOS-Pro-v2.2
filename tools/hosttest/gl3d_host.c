/* Host execution of the real software-3D renderer.  This validates geometry,
 * depth and presentation; it deliberately makes no hardware-GPU claim. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"

static picoapi_t fake;
picoapi_t *api = &fake;
static int blits;
static int host_blit(const u8 *frame, int fw, int fh, int x, int y, int w, int h)
{
    (void)frame; (void)fw; (void)fh; (void)x; (void)y; (void)w; (void)h; blits++;
    return 0;
}

#include "../../apps/gl3d.c"

static void require(int cond, const char *what)
{
    if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

static int shaded_pixels(void)
{
    int n = 0;
    for (int i = 0; i < W * H; i++) if (fb[i] >= PAL3D) n++;
    return n;
}

static void run_model(void (*build)(void), const char *name)
{
    build();
    require(nv > 0 && nv <= MAXV && nt > 0 && nt <= MAXT, name);
    make_matrix(20, 30, 0);
    render(800);
    require(shaded_pixels() > 80, "model produced too few shaded pixels");
}

int main(void)
{
    fake.blit_rect = host_blit;
    PW = 600; PH = 384; W = 300; H = 192;   /* same surface as 640x480 desktop */
    fb = calloc((size_t)W * H, 1);
    zb = calloc((size_t)W * H, sizeof *zb);
    pres = calloc((size_t)PW * PH, 1);
    require(fb && zb && pres, "host buffers");

    run_model(model_cube, "cube bounds");
    run_model(model_pyramid, "pyramid bounds");
    run_model(model_gem, "gem bounds");
    run_model(model_torus, "torus bounds");
    run_model(model_ball, "ball bounds");
    puts("ok: five real models produced perspective-shaded pixels within bounds");

    model_cube(); make_matrix(20, 30, 0); render(800); present();
    require(blits == 1, "one complete software-3D present");
    for (int y = 0; y < PH; y += 2) for (int x = 0; x < PW; x += 2) {
        u8 v = pres[y * PW + x];
        require(pres[y * PW + x + 1] == v && pres[(y + 1) * PW + x] == v &&
                pres[(y + 1) * PW + x + 1] == v, "2x2 presentation expansion");
    }
    puts("ok: every output pixel uses the expected 2x2 source pixel");

    /* Direct depth-buffer ordering: a farther coplanar triangle cannot erase
     * a nearer one; a subsequently nearer triangle must replace it. */
    W = H = 20;
    memset(fb, 0, (size_t)W * H);
    for (int i = 0; i < W * H; i++) zb[i] = 0x7FFF;
    fill_tri(2, 2, 100, 18, 2, 100, 2, 18, 100, 220);
    require(fb[5 * W + 5] == 220, "initial near triangle");
    fill_tri(2, 2, 200, 18, 2, 200, 2, 18, 200, 221);
    require(fb[5 * W + 5] == 220, "farther triangle overwrote near depth");
    fill_tri(2, 2, 50, 18, 2, 50, 2, 18, 50, 222);
    require(fb[5 * W + 5] == 222, "nearer triangle did not replace depth");
    puts("ok: z-buffer rejects farther pixels and accepts nearer pixels");

    free(fb); free(zb); free(pres);
    puts("PASS: software 3D geometry, five models, z-buffer and presentation");
    return 0;
}
