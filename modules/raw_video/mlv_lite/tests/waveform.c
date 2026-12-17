#include "../meter_delivery.h"
static uint32_t wave_time, wave_cost;
static uint32_t wave_now(void) { return wave_time += wave_cost; }
#define WAVE_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static int wave_test(uint32_t *frame)
{
    static struct fhd_meter wave;
    static struct meter_delivery queue;
    for (unsigned y=0; y<774; y++)
        for (unsigned x=0; x<912; x++)
        {
            unsigned g = x < 456 ? 0 : 16383;
            frame[y*912+x] = (y & 1) ? g : g << 16;
        }
    wave_cost = 1;
    WAVE_CHECK(meter_read(&wave,frame,wave_time,wave_now,METER_WAVE));
    for (int x=0; x<48; x++)
        for (int y=0; y<27; y++)
            WAVE_CHECK(wave.cells[y][x] == (y == (x<24 ? 26 : 0) ? 108 : 0));
    WAVE_CHECK(wave.clipped[1]==648 && !wave.clipped[0] && !wave.clipped[2]);
    wave_cost=310;
    WAVE_CHECK(!meter_read(&wave,frame,wave_time,wave_now,METER_WAVE) && !wave.valid);
    wave_cost=0;
    WAVE_CHECK(!meter_read(&wave,frame,wave_time-100000,wave_now,METER_WAVE));
    /* Short LJ crop fits the same allocation. Publish through the real mailbox. */
    struct meter_raster v={3934,1265,0,0,1920,600,14,10};
    for (unsigned i=0; i<3934*600/4; i++) frame[i]=~0u;
    meter_begin(&queue,METER_WAVE+1,wave_time);
    meter_offer(&queue,frame,&v,wave_time,wave_now);
    WAVE_CHECK(queue.ready);
    meter_consume(&queue,&wave);
    WAVE_CHECK(!queue.ready && wave.valid && wave.guide==METER_WAVE);
    for (int x=0; x<48; x++) WAVE_CHECK(wave.cells[0][x]==108);
    return 0;
}
#ifndef EMBEDDED_TEST
static uint32_t image[912*774];
int main(void) { return wave_test(image); }
#endif
