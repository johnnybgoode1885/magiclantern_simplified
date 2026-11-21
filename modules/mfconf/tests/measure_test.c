/* Host test: cc -I.. -o ./mfconf_measure measure_test.c && ./mfconf_measure
 * Synthetic Live View focus rack: a textured scene is box-blurred by a
 * varying radius (defocus), noise is added, and the frames are fed through
 * mf_measure + mf_track like the module does. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../focus_state.h"

#define W 720
#define H 480
#define PITCH (W * 2)

static unsigned char scene[H][W];
static unsigned char frame[H * PITCH];

static void make_frame(int radius, unsigned seed)
{
    static int tmp[H][W];
    srand(seed);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int s = 0, n = 0;
            for (int dx = -radius; dx <= radius; dx++) {
                int xx = x + dx; if (xx < 0 || xx >= W) continue;
                s += scene[y][xx]; n++;
            }
            tmp[y][x] = s / n;
        }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int s = 0, n = 0;
            for (int dy = -radius; dy <= radius; dy++) {
                int yy = y + dy; if (yy < 0 || yy >= H) continue;
                s += tmp[yy][x]; n++;
            }
            int v = s / n + (rand() % 7) - 3;          /* sensor noise */
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            frame[y * PITCH + x * 2] = 128;            /* U / V */
            frame[y * PITCH + x * 2 + 1] = v;          /* Y */
        }
}

static int measure(int *mean)
{
    unsigned int hash;
    return mf_measure(frame, W, H, PITCH, 5, mean, &hash);
}

int main(void)
{
    srand(1);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            scene[y][x] = ((x / 6 + y / 9) & 1) ? 170 : 70;   /* edges */
    for (int i = 0; i < 4000; i++) {                          /* blobs */
        int cx = rand() % W, cy = rand() % H, v = rand() % 256;
        for (int y = cy; y < cy + 3 && y < H; y++)
            for (int x = cx; x < cx + 3 && x < W; x++) scene[y][x] = v;
    }

    /* Score must fall monotonically with defocus. */
    int prev = 1 << 30, mean;
    for (int r = 0; r <= 8; r++) {
        make_frame(r, 100 + r);
        int s = measure(&mean);
        printf("blur %d: score %d mean %d\n", r, s, mean);
        assert(s >= 0 && s < (1 << 18));
        assert(s < prev);
        prev = s;
    }

    /* Rack: far -> through focus -> overshoot -> back to focus. */
    int seq[] = { 8,8,7,6,5,4,3,2,1,0,0,1,2,3,4,4,3,2,1,0,0,0,0,0,0 };
    int n = sizeof(seq) / sizeof(seq[0]);
    struct mf_tracker t;
    mf_reset(&t);
    const char *names[] = { "unavail", "search", "sharper", "softer", "CONFIRM" };
    int confirmed_defocused = 0;
    enum mf_focus_status st = MF_UNAVAILABLE;
    for (int i = 0; i < n; i++) {
        make_frame(seq[i], 1000 + i);
        int s = measure(&mean);
        st = mf_track(&t, s, mean, 4);
        printf("frame %2d blur %d score %5d -> %s\n", i, seq[i], s, names[st]);
        if (st == MF_CONFIRMED && seq[i] >= 2) confirmed_defocused = 1;
    }
    assert(!confirmed_defocused);
    assert(st == MF_CONFIRMED);

    puts("mfconf measure tests passed");
    return 0;
}
