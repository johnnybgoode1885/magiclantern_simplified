#include "../meter_delivery.h"
static uint32_t spot_clock(void){return 80000;}
static int spot_test(uint32_t *frame)
{
    static struct fhd_meter m;
    for (unsigned y=0;y<774;y++)
        for (unsigned x=0;x<912;x++)
        {
            unsigned g=x<456 ? 0 : 16383;
            frame[y*912+x]=y&1 ? (8192u<<16)|4096 : (g<<16)|2048;
        }
    for (int mode=METER_LEFT;mode<=METER_RIGHT;mode++)
    {
        if (!meter_read(&m,frame,0,spot_clock,mode)) return 111;
        if (m.spot.r!=2048 || m.spot.b!=8192 || m.spot.clips!=24u*(mode-METER_LEFT)) return 112;
        if (m.spot.g!=(mode==METER_LEFT?2048u:mode==METER_CENTER?6144u:10240u)) return 113;
        if (m.clipped[1]!=648 || m.clipped[0] || m.clipped[2]) return 114;
    }
    if (meter_read(&m,frame,0u-20000,spot_clock,METER_CENTER) || m.valid) return 115;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){static uint32_t frame[912*774];return spot_test(frame);}
#endif
