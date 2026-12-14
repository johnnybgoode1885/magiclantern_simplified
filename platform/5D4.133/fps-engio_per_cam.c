#include "dryos.h"
#include "propvalues.h"
#include "fps-engio_per_cam.h"
#include "platform/live_buffers.h"

/* Canon writes the TG tables without updating the ENGIO shadows.
 * Present the register encoding expected by fps-engio.c. */
int fps_5d4_timing(unsigned *clocks, unsigned *lines)
{
    return LV_NON_PAUSED && is_movie_mode() && timing_5d4_read(clocks, lines);
}

int get_fps_register_a(void)
{
    unsigned clocks, lines;
    if (!fps_5d4_timing(&clocks, &lines)) return 0;
    return (clocks - 1) * 0x10001u;
}

int get_fps_register_a_default(void)
{
    return get_fps_register_a();
}

int get_fps_register_b(void)
{
    unsigned clocks, lines;
    if (!fps_5d4_timing(&clocks, &lines)) return 0;
    return lines - 1;
}
