/* Settings comparisons inspired by M10 m10settings.py (94e2eff).
 * Use ML's existing property cache, never M10 property IDs. The session
 * writer is the only owner and flushes this bounded trace after recording. */
#ifndef FHD_SETTINGS_H
#define FHD_SETTINGS_H
#include <stdint.h>

enum { SETTINGS_MAX = 16 };
struct fhd_settings {
    int mode, resolution, fps, crop, af, stabilizer, metering, tv, av, iso, auto_iso, wb, kelvin;
};
struct settings_event {
    uint32_t ms;
    struct fhd_settings value;
};
struct settings_trace {
    struct settings_event changes[SETTINGS_MAX];
    struct fhd_settings last;
    unsigned count, dropped;
};

static inline void settings_note(struct settings_trace *trace, uint32_t ms, struct fhd_settings s)
{
    /* Compare the fields, including auto ISO. A zero reading is preserved. */
    const struct fhd_settings *p = &trace->last;
    if (trace->count && p->mode == s.mode && p->resolution == s.resolution &&
        p->fps == s.fps && p->crop == s.crop && p->af == s.af &&
        p->stabilizer == s.stabilizer && p->metering == s.metering &&
        p->tv == s.tv && p->av == s.av && p->iso == s.iso &&
        p->auto_iso == s.auto_iso && p->wb == s.wb && p->kelvin == s.kelvin)
        return;

    trace->last = s;
    if (trace->count == SETTINGS_MAX)
    {
        trace->dropped++;
        return;
    }
    trace->changes[trace->count++] = (struct settings_event){ms, s};
}
#endif
