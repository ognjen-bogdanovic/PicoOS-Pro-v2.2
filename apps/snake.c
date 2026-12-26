/* snake.pico -- the other classic, in about 120 lines.
 * Same trick as tetris: only the head, the old tail and the food are
 * repainted each frame, so it stays smooth on a slow machine. */
#include "picoapp.h"

#define W 38
#define H 18
static int OX = 2, OY = 2;
#define MAXLEN (W * H)

static s16 sx[MAXLEN], sy[MAXLEN];
static int head, len;
static int dx, dy;
static int fx, fy;
static int score, dead;

/* ---- sound through the real PCM driver (HDA / AC'97 / ES1370) ----
 * A laptop has no PC speaker, so api->beep() is silent there. This keeps a
 * 48 kHz stereo PCM stream open while the game runs, feeds it a few
 * milliseconds of silence at a time and mixes a short beep in when the snake
 * eats. The desktop volume slider applies, so this also exercises the audio
 * driver. No PCM device (or one taken by another program): PC speaker. */
#define SND_RATE   48000
#define SND_CHUNK  240                     /* 5 ms */
#define SND_AHEAD  60                      /* keep about 60 ms queued: low latency */
static int snd_open, snd_tone_left, snd_phase;
static u32 snd_written;                    /* frames handed to the driver (32-bit: no 64-bit maths without libgcc) */
static u32 snd_t0;

static void snd_init(void)
{
    if (api->version < 20 || !api->audio_open || !api->audio_write || !api->audio_close ||
        !api->audio_count || api->audio_count() < 1) return;
    if (api->audio_open(SND_RATE, 2) < 0) return;
    snd_open = 1; snd_written = 0; snd_t0 = 0;
}

static void snd_beep(void)
{
    if (!snd_open) { api->beep(700, 20); return; }
    snd_tone_left = SND_RATE * 70 / 1000;  /* 70 ms */
    snd_phase = 0;
}

static void snd_service(void)
{
    if (!snd_open) return;
    u32 now = api->ms();
    if (!snd_t0) snd_t0 = now ? now : 1;
    for (int n = 0; n < 8; n++) {
        int queued = (int)(snd_written / (SND_RATE / 1000)) - (int)(now - snd_t0);   /* ms still waiting to be played */
        if (queued >= SND_AHEAD) break;
        short buf[SND_CHUNK * 2];
        for (int i = 0; i < SND_CHUNK; i++) {
            int v = 0;
            if (snd_tone_left > 0) {
                int total = SND_RATE * 70 / 1000, pos = total - snd_tone_left;
                snd_phase += 700 * 256;                       /* 700 Hz square-ish wave */
                int sq = (snd_phase / SND_RATE) & 1 ? -1 : 1;
                int edge = pos < 240 ? pos : (snd_tone_left < 240 ? snd_tone_left : 240);   /* 5 ms fades: no clicks */
                v = sq * 5000 * edge / 240;
                snd_tone_left--;
            }
            buf[i * 2] = buf[i * 2 + 1] = (short)v;
        }
        int wrote = api->audio_write(buf, SND_CHUNK);
        if (wrote < 0) { api->audio_close(); snd_open = 0; return; }
        if (wrote == 0) break;                                 /* ring full */
        snd_written += (u32)wrote;
        if (wrote < SND_CHUNK) break;
    }
}

static void snd_done(void)
{
    if (snd_open) { api->audio_close(); snd_open = 0; }
}

static int hits_body(int x, int y)
{
    for (int i = 0; i < len; i++) {
        int j = (head - i + MAXLEN) % MAXLEN;
        if (sx[j] == x && sy[j] == y) return 1;
    }
    return 0;
}

static void put(int x, int y, const char *s, u8 fg)
{
    api->setcolor(fg, BLACK);
    api->gotoxy(OX + x, OY + y);
    api->puts(s);
}

static void place_food(void)
{
    do {
        fx = (int)(api->rand() % W);
        fy = (int)(api->rand() % H);
    } while (hits_body(fx, fy));
    put(fx, fy, "*", LRED);
}

int app_main(int argc, char **argv)
{
    (void)argc; (void)argv;

    api->setcolor(LGREY, BLACK);
    api->clear();

    OX = (api->width()  - W) / 2;  if (OX < 2) OX = 2;
    OY = (api->height() - H) / 3;  if (OY < 2) OY = 2;

    api->setcolor(DGREY, BLACK);
    api->gotoxy(OX - 1, OY - 1);
    for (int i = 0; i < W + 2; i++) api->putc('-');
    api->gotoxy(OX - 1, OY + H);
    for (int i = 0; i < W + 2; i++) api->putc('-');
    for (int y = 0; y < H; y++) {
        api->gotoxy(OX - 1, OY + y);     api->putc('|');
        api->gotoxy(OX + W, OY + y);     api->putc('|');
    }

    snd_init();
    head = 0; len = 4; dx = 1; dy = 0; score = 0; dead = 0;
    sx[0] = W / 2; sy[0] = H / 2;
    place_food();

    u32 last = api->ticks();
    int delay = 12;

    while (!dead) {
        snd_service();
        int k = api->poll();
        if (k == 'q' || k == 'Q' || k == 27) break;
        if ((k == KEY_UP    || k == 'w') && dy == 0) { dx = 0; dy = -1; }
        if ((k == KEY_DOWN  || k == 's') && dy == 0) { dx = 0; dy =  1; }
        if ((k == KEY_LEFT  || k == 'a') && dx == 0) { dx = -1; dy = 0; }
        if ((k == KEY_RIGHT || k == 'd') && dx == 0) { dx =  1; dy = 0; }

        u32 now = api->ticks();
        if ((int)(now - last) < delay) { api->sleep(5); continue; }
        last = now;

        int nx = sx[head] + dx, ny = sy[head] + dy;
        if (nx < 0 || nx >= W || ny < 0 || ny >= H || hits_body(nx, ny)) {
            dead = 1;
            break;
        }

        int tail = (head - len + 1 + MAXLEN) % MAXLEN;
        int grew = (nx == fx && ny == fy);
        if (!grew) put(sx[tail], sy[tail], " ", BLACK);
        else {
            len++;
            score += 10;
            if (delay > 4) delay--;
            snd_beep();
            place_food();
        }

        put(sx[head], sy[head], "o", LGREEN);
        head = (head + 1) % MAXLEN;
        sx[head] = (s16)nx; sy[head] = (s16)ny;
        put(nx, ny, "@", WHITE);

        api->setcolor(WHITE, BLACK);
        api->gotoxy(OX, OY + H + 2);
        api->printf("score %d   length %d   q to quit   ", score, len);
    }

    snd_done();
    api->setcolor(dead ? LRED : LGREY, BLACK);
    api->gotoxy(OX, OY + H + 4);
    api->printf(dead ? "game over -- score %d\n" : "bye -- score %d\n", score);
    api->setcolor(LGREY, BLACK);
    if (dead) { api->puts("  press a key"); api->getkey(); }
    api->clear();
    return 0;
}
