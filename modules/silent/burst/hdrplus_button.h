/* The half-press as a stop button. On the 5D4 it also reads as pressed after a
 * release from software, so it counts only once it has been seen up since our
 * last release, and then only if it is held. */
enum { NIGHT_HOLD = 300 };              /* ms */
static volatile int night_up;           /* 0 not yet, 1 seen up, 2 down again since night_down */
static volatile int night_down;
static volatile int night_latched;      /* it stays down after a release: no use as a button */

static int night_pressed(void)
{
    if (!get_halfshutter_pressed())
    {
        night_up = 1;
        return 0;
    }
    if (!night_up || night_latched) return 0;
    if (night_up == 1)
    {
        night_down = get_ms_clock();
        night_up = 2;
    }
    return get_ms_clock() - night_down >= NIGHT_HOLD;
}
