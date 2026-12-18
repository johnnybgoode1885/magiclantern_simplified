/* From mlv_lite: cc -std=c99 tests/fhd_aids.c -o /tmp/fhd_aids && /tmp/fhd_aids */
#include <assert.h>
#include "../fhd_meter.h"
#include "../fhd_settings.h"
#include "../fhd_remaining.h"
#include "../../../../platform/5D4.133/include/platform/preview_aids.h"

static uint32_t raw[774*912], ticks, delay;
static uint8_t yuv[506*1856];
static uint32_t clock_us(void) { return ticks += delay; }

int main(void)
{
    struct fhd_meter m;
    unsigned p = 32*912 + 9;
    raw[p+912] = 16300;
    assert(meter_sample(&m, raw, 0, clock_us));
    assert(m.clipped[1] == 1 && m.cells[0][0] == 2);
    assert(!meter_fresh(&m, 750000));
    delay = 400;
    assert(!meter_sample(&m, raw, ticks, clock_us) && !m.valid);

    aid_tile tile;
    uint8_t *center = yuv + 253*1856 + 901;
    center[0] = 255;
    assert(aid_build(tile, yuv, 900, 506, 1856, AID_PEAK, 0, 0, 48));
    assert(tile[27][48] == 8);
    assert(!aid_build(tile, yuv, 900, 506, 1856, AID_FALSE, 90, 90, 0));
    assert(aid_build(tile, yuv, 900, 506, 1856, AID_FALSE, 16, 235, 0));
    assert(tile[0][0] == 9);
    assert(aid_angle(25000,50) == 1800 && aid_angle(24000,50) == 1728);
    assert(!aid_angle(25000,0));

    struct settings_trace t = {0};
    struct fhd_settings s = {.iso = 80};
    settings_note(&t, 0, s);
    settings_note(&t, 500, s);
    assert(t.count == 1);
    s.iso = 0;
    settings_note(&t, 1000, s);
    assert(t.count == 2 && t.changes[0].value.iso == 80);
    struct remaining_window w = {0};
    assert(remaining_seconds(&w, 2000, 50000, 50, 25000, 160000, 140000, 50000, 10000, 1) == 4);
    assert(remaining_seconds(&w, 2500, 62000, 62, 25000, 160000, 98000, 62000, 10000, 0) == -1);
    return 0;
}
