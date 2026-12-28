/* One line per electronic series. Keep the step list and frame times
 * together so the same code can be checked with the 5D4 formatter. */
#include "electronic/night_api.h"

static void electronic_log(const struct night_state *s, int ms)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/NIGHT.LOG");
    if (!f) return;
    my_fprintf(f, "%s wanted %d kept %d lost %d bad %d places %d files %d error %d errno %d reason %d pinned %d iso %x us %d start_ms %d span_ms %d write_ms %d longest_ms %d all_ms %d",
               s->name[0] ? s->name : "-", s->wanted, s->kept, s->lost, s->bad, s->places, s->files, s->error, s->card_errno, s->reason, s->pinned,
               s->iso_code, s->exposure_us, s->start_ms, s->span_ms, s->write_ms, s->longest_ms, ms);
    /* The steps of the series and when each began, letters as at night_step() */
    enum { STEPS = 640 };
    static char steps[STEPS + NIGHT_TAIL];
    int n = snprintf(steps, sizeof(steps), " steps");
    for (unsigned i = 0; n < STEPS - 16; i++)
    {
        const uint32_t step = night_step(i);
        if (!step) break;
        steps[n++] = ' ';
        steps[n++] = step >> 24;
        n += snprintf(steps + n, sizeof(steps) - n, "%d", (int)(step & 0xffffff));
    }
    n += night_tail(steps + n, s);
    steps[n++] = '\n';
    FIO_WriteFile(f, steps, n);
    FIO_CloseFile(f);
}
