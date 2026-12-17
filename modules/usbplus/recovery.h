#ifndef USBPLUS_RECOVERY_H
#define USBPLUS_RECOVERY_H
/* One boot only. Only the seconds task advances this state machine. */
enum recovery_stage { REC_OFF, REC_WATCH, REC_WAIT, REC_COUNTDOWN, REC_SPENT };
enum recovery_cause { REC_NONE, REC_ML_FATAL, REC_CANON_ASSERT, REC_HEARTBEAT };
struct recovery_watch {
    unsigned stage, cause;
    uint32_t fatal, asserts, beat, last_beat, last_sample, quiet_since;
    int running;
};

static void recovery_arm(struct recovery_watch *w, uint32_t now,
                         uint32_t fatal, uint32_t asserts, uint32_t beat)
{
    if (w->stage != REC_OFF) return;
    *w = (struct recovery_watch){ .stage=REC_WATCH, .fatal=fatal, .asserts=asserts,
        .beat=beat, .last_beat=now, .last_sample=now };
}

static int recovery_step(struct recovery_watch *w, uint32_t now,
                         uint32_t fatal, uint32_t asserts, uint32_t beat, int busy)
{
    if (w->stage == REC_OFF || w->stage == REC_SPENT) return 0;
    /* A suspended observer cannot establish continuous idleness. */
    if (now - w->last_sample > 2500) busy = 1;
    w->last_sample = now;
    if (w->beat != beat)
    {
        w->running = 1;
        w->beat = beat;
        w->last_beat = now;
    }
    if (busy) w->last_beat = now;
    w->cause = fatal != w->fatal ? REC_ML_FATAL :
               asserts != w->asserts ? REC_CANON_ASSERT :
               w->running && now - w->last_beat >= 30000 ? REC_HEARTBEAT : REC_NONE;
    if (!w->cause || busy)
    {
        w->stage = w->cause ? REC_WAIT : REC_WATCH;
        return 0;
    }
    if (w->stage != REC_COUNTDOWN)
    {
        w->stage = REC_COUNTDOWN;
        w->quiet_since = now;
        return 0;
    }
    if (now - w->quiet_since < 10000) return 0;
    w->stage = REC_SPENT;
    return 1;
}
#endif
