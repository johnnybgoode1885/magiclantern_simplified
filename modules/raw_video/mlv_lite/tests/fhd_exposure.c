#include "../fhd_meter.h"
#define EXP_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static uint32_t exp_tick, exp_step;
static uint32_t exp_clock(void) { exp_tick += exp_step; return exp_tick; }

static int exposure_test(uint32_t *raw, struct fhd_meter *m)
{
    const unsigned p = 24*912 + 4;
    exp_tick = UINT32_MAX-80;
    exp_step = 1;
    for (unsigned i=0; i<912*774; i++) raw[i]=4100u*65537;
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,1));
    EXP_CHECK(!m->exposure.black && m->exposure.room10==ROOM_UNKNOWN);
    for (unsigned i=912; i<1824; i++) raw[i]=4090u+(4110u<<16);
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,1));
    EXP_CHECK(m->exposure.black==4100 && m->exposure.sigma10==100);
    EXP_CHECK(m->exposure.low==1296 && m->cells[0][0]==8);
    EXP_CHECK(m->exposure.room10==ROOM_UNKNOWN);
    for (unsigned i=0; i<6; i++) raw[p+19*i]=10200u*65537;
    raw[p+912]=10200u*65537;
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,1));
    EXP_CHECK(m->exposure.room10==10 && m->exposure.low==1290);
    raw[p+19+912]=16300u+(4100u<<16);
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,1));
    EXP_CHECK(m->exposure.room10==ROOM_CLIPPED && m->cells[0][1]==2);
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,2));
    EXP_CHECK(m->exposure.room10==10 && m->clipped[1]==1 && m->cells[0][1]==2);
    for (unsigned i=2; i<=5; i++) raw[p+19*i+912]=raw[p+19+912];
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,2));
    EXP_CHECK(m->exposure.room10==10 && m->clipped[1]==5);
    raw[p+19*6+912]=raw[p+19+912];
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,2));
    EXP_CHECK(m->exposure.room10==ROOM_CLIPPED && m->clipped[1]==6);
    EXP_CHECK(meter_sample(m,raw,exp_tick,exp_clock));
    EXP_CHECK(!m->guide && !m->exposure.low && !m->cells[1][0]);
    raw[912+7]=65535;
    EXP_CHECK(meter_read(m,raw,exp_tick,exp_clock,2));
    EXP_CHECK(!m->exposure.black && m->exposure.room10==ROOM_UNKNOWN);
    EXP_CHECK(m->cells[0][1]==2 && !m->exposure.low);
    exp_step=300;
    EXP_CHECK(!meter_read(m,raw,exp_tick,exp_clock,1) && !m->valid);
    EXP_CHECK(meter_sqrt(UINT32_MAX)==65535 && meter_sqrt(99)==9);
    return 0;
}
#ifndef EMBEDDED_TEST
static uint32_t frame[912*774];
static struct fhd_meter meter;
int main(void) { return exposure_test(frame,&meter); }
#endif
