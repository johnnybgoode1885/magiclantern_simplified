/* Host test: cc -I.. -o ./mfconf_test state_test.c && ./mfconf_test */
#include <assert.h>
#include <stdio.h>
#include "../focus_state.h"

static enum mf_focus_status feed(struct mf_tracker *t, int score, int n)
{
    enum mf_focus_status st = MF_UNAVAILABLE;
    for (int i = 0; i < n; i++) st = mf_track(t, score, 100, 4);
    return st;
}

int main(void)
{
    struct mf_tracker t;
    mf_reset(&t);

    /* No image */
    assert(mf_track(&t, -1, 100, 4) == MF_UNAVAILABLE);

    /* Static scene, no focus movement: never confirms */
    assert(feed(&t, 1000, 100) == MF_SEARCHING);

    /* Rack focus: defocused -> sharp -> past peak -> back to peak */
    mf_reset(&t);
    feed(&t, 400, 10);
    enum mf_focus_status st = MF_SEARCHING;
    int saw_sharper = 0;
    for (int s = 400; s <= 1000; s += 50) {
        st = mf_track(&t, s, 100, 4);
        if (st == MF_SHARPER) saw_sharper = 1;
    }
    assert(saw_sharper);
    st = feed(&t, 1000, 5);
    assert(st == MF_CONFIRMED);

    /* Overshoot: becomes softer */
    int saw_softer = 0;
    for (int s = 1000; s >= 600; s -= 50) {
        st = mf_track(&t, s, 100, 4);
        if (st == MF_SOFTER) saw_softer = 1;
    }
    assert(saw_softer && st != MF_CONFIRMED);

    /* Back to peak: confirmed again */
    for (int s = 600; s <= 1000; s += 50) st = mf_track(&t, s, 100, 4);
    st = feed(&t, 1000, 5);
    assert(st == MF_CONFIRMED);

    /* Small noise around peak keeps confirmation (hysteresis) */
    assert(mf_track(&t, 950, 100, 4) == MF_CONFIRMED);
    assert(mf_track(&t, 1010, 100, 4) == MF_CONFIRMED);

    /* Big brightness change resets */
    assert(mf_track(&t, 1000, 200, 4) == MF_SEARCHING);

    /* Parking defocused for a long time must not become a false confirm */
    mf_reset(&t);
    feed(&t, 400, 5);
    for (int s = 400; s <= 1000; s += 100) mf_track(&t, s, 100, 4);
    for (int s = 1000; s >= 700; s -= 100) mf_track(&t, s, 100, 4);
    for (int i = 0; i < 2000; i++) {
        st = mf_track(&t, 700, 100, 4);
        assert(st != MF_CONFIRMED);
    }

    puts("mfconf state tests passed");
    return 0;
}
