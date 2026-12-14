#include "dryos.h"
#include "propvalues.h"

#ifndef READ_WORD
#define READ_WORD(address) (*(volatile uint32_t *)(uintptr_t)(address))
#endif

const uint32_t rawprobe_abi = 1;
enum { ROWS = 80, SAMPLES = 5 };
static uint32_t saved[SAMPLES][ROWS][3];
static unsigned count, draining;
static unsigned cursor;

static int mode_ok(unsigned state)
{
    return lv && is_movie_mode() && (unsigned)RECORDING_STATE == state &&
           video_mode_resolution == 3 && video_mode_fps == 25;
}

static int snapshot(unsigned state)
{
    uint32_t (*rows)[3] = saved[count];
    if (READ_WORD(0xfe234554) != 0x3c654 || READ_WORD(0xfe1129f0) != 0x7bdc ||
        !mode_ok(state))
        return 0;

    uint32_t root = READ_WORD(0x9fe8);
    uint32_t physical = root & 0x3fffffff;
    if ((root & 0x80000003) || physical < 0x4000 || physical > 0x03f00000)
        return 0;
    uint32_t shadow = root | 0x40000000;
    rows[0][0] = 1;
    rows[69][0] = state;
    rows[69][1] = READ_WORD(shadow + 0x551c);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned slot = 0x3f064 + 8 * (46+i);
        rows[70+i][0] = READ_WORD(slot);
        rows[70+i][1] = READ_WORD(slot+4);
        rows[70+i][2] = READ_WORD(shadow + 0x58804 + 256*i);
    }
    rows[0][1] = root;
    rows[0][2] = get_ms_clock();
    rows[1][0] = READ_WORD(shadow + 0x5518);
    for (unsigned i = 0; i < 12; ++i)
        rows[2 + i / 3][i % 3] = READ_WORD(shadow + 0x5440 + 4 * i);
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t channel = shadow + 0x58800 + 0x100 * i;
        rows[6 + i][0] = READ_WORD(channel + 8);
        rows[6 + i][1] = READ_WORD(channel + 16);
        rows[6 + i][2] = READ_WORD(channel + 24);
        rows[10 + i][0] = READ_WORD(0x9e7c + 4 * (46 + i));
        rows[10 + i][1] = READ_WORD(0x3c670 + 40 * i + 8);
        rows[10 + i][2] = READ_WORD(0x3c710 + 16 * i + 12);
        rows[14 + i][0] = READ_WORD(0x3c710 + 16 * i + 8);
        rows[14 + i][1] = READ_WORD(channel);
        rows[14 + i][2] = READ_WORD(channel + 8);
    }
    for (unsigned route = 0; route < 134; ++route) {
        uint32_t offset = READ_WORD(0xfeb82960 + 12 * route);
        if (offset >= 0xa00 || (offset & 3))
            return 0;
        rows[19 + route / 3][route % 3] = READ_WORD(shadow + 0x5000 + offset);
    }
    for (unsigned i = 0; i < 4; ++i) {
        unsigned channel = 46 + i;
        rows[64 + i][0] = READ_WORD(0x41acff7c + 8 * channel);
        rows[64 + i][1] = READ_WORD(0x41acff80 + 8 * channel);
        rows[64 + i][2] = READ_WORD(0x41ac1368 + 4 * channel);
    }
    rows[68][0] = READ_WORD(0x41ac14b8);
    rows[68][1] = READ_WORD(shadow + 0x58a08);
    rows[68][2] = READ_WORD(shadow + 0x58b08);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned slot = 0x3f064 + 8 * (46+i);
        rows[74+i][0] = READ_WORD(slot);
        rows[74+i][1] = READ_WORD(slot+4);
        rows[74+i][2] = READ_WORD(0x41acff7c + 8 * (46+i));
    }
    rows[78][0] = READ_WORD(shadow + 0x5944);
    rows[78][1] = READ_WORD(0x41ac3414);
    rows[78][2] = READ_WORD(0x41ad6b14);
    rows[79][0] = READ_WORD(0x3ccf8);
    rows[79][1] = READ_WORD(0x3cd68);
    rows[79][2] = RECORDING_STATE;
    rows[69][2] = READ_WORD(shadow + 0x551c);
    rows[1][1] = READ_WORD(shadow + 0x5518);
    rows[1][2] = READ_WORD(0x9fe8);
    rows[18][0] = mode_ok(state);
    rows[18][1] = get_ms_clock();
    rows[18][2] = READ_WORD(shadow + 0x5450);
    return 1;
}

/* One idle baseline and at most four recording samples. Each host poll
 * takes at most one snapshot. No task, sleep, MMIO or recording control. */
void rawprobe_run(uint32_t out[4])
{
    memset(out, 0, 4 * sizeof(*out));
    if (!draining) {
        unsigned state = RECORDING_STATE;
        if (!count || (state == 2 && count < SAMPLES)) {
            if (!snapshot(count ? 2 : 0))
                return;
            ++count;
        } else if (count > 1 && !state) {
            draining = 1;
        }
        out[0] = 0x5354ffff;
        out[1] = count;
        out[2] = state;
        out[3] = draining;
        return;
    }
    if (cursor >= count * ROWS)
        return;
    out[0] = 0x53540000 | cursor;
    memcpy(out+1, saved[cursor / ROWS][cursor % ROWS], 12);
    ++cursor;
}
