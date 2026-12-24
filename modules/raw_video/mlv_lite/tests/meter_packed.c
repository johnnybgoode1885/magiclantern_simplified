#include "../meter_delivery.h"
#include "../lj_precapture.h"
#include "../fhd_lj_geometry.h"
#include "../fhd_lj_huffman.h"
#define MP(x) do { if (!(x)) return __LINE__; } while (0)
static uint32_t mp_time;
static uint32_t mp_now(void) { return mp_time; }
static struct meter_delivery delivery;
static struct fhd_meter result;

static int packed_tests(uint32_t *raw)
{
    uint16_t stream[] = {0xabc1,0x2300,0xfed4,0x5600};
    MP(meter_pair(stream,12)==0x01230abcu);
    MP(meter_pair(stream+2,14)==0x05603fb5u);
    unsigned red,green1,green2,blue;
    struct meter_raster v={4,2,0,0,4,2,12,12};
    meter_quad(stream,&v,&red,&green1,&green2,&blue);
    MP(red==0xfed*4 && green1==0xabc*4 && green2==0x456*4 && blue==0x123*4);
    v.bits=v.precision=14;
    meter_quad(stream,&v,&red,&green1,&green2,&blue);
    MP(green1==0x2af0 && blue==0x1230 && red==0x3fb5 && green2==0x560);
    v.precision=10;
    meter_quad(stream,&v,&red,&green1,&green2,&blue);
    MP(red==0x3fb0 && green2==0x560);
    v=(struct meter_raster){6156,2166,0,0,4104,2166,12,12};
    MP(meter_geometry(&v));
    v.x=4; MP(!meter_geometry(&v));
    v.x=0; v.height=0; MP(!meter_geometry(&v));
    v.height=2166; v.y=1; MP(!meter_geometry(&v));
    v.y=0; v.precision=14; MP(!meter_geometry(&v));
    v.precision=12;
    mp_time=0xfffffff0u;
    meter_begin(&delivery,2,mp_time);
    meter_offer(&delivery,raw,&v,mp_time,mp_now);
    MP(delivery.ready && delivery.result.valid);
    meter_offer(&delivery,0,&v,mp_time+500000,mp_now);
    meter_consume(&delivery,&result);
    MP(!delivery.ready && result.valid && result.nominal_bits==12);
    mp_time+=499999;
    meter_offer(&delivery,raw,&v,mp_time,mp_now);
    MP(!delivery.ready);
    mp_time++;
    meter_offer(&delivery,raw,&v,mp_time,mp_now);
    MP(delivery.ready);
    meter_begin(&delivery,0,mp_time);
    meter_offer(&delivery,raw,&v,mp_time,mp_now);
    MP(!delivery.ready);
    static const unsigned sizes[][2]={{4104,2166},{2560,1440},{1920,1080},
                                         {1280,720},{4096,2160},{2064,2160}};
    for (unsigned k=0; k<sizeof(sizes)/sizeof(sizes[0]); k++)
    {
        v.width=sizes[k][0]; v.height=sizes[k][1];
        v.x=((4104-v.width)/2)&~3u;
        v.y=((2166-v.height)/2)&~1u;
        MP(meter_scan(&result,raw,mp_time,mp_now,1,&v));
        MP(result.exposure.room10==ROOM_CLIPPED && result.cells[26][47]==7);
    }
    for (unsigned k=0; k<LJ_WINDOW_COUNT; k++)
    {
        const struct lj_window *w=lj_window_for(k);
        for (int f=1; f<LJ_FORMAT_COUNT; f++)
        {
            v=(struct meter_raster){LJ_CAPTURE_PITCH,LJ_CAPTURE_H,w->x,w->y,
                                    w->width,w->height,14,lj_depth(f)};
            MP(meter_scan(&result,raw,mp_time,mp_now,2,&v));
            MP(result.nominal_bits==lj_depth(f));
            MP(result.clipped[0]==1296 && result.clipped[1]==1296 && result.clipped[2]==1296);
            MP(result.exposure.room10==ROOM_CLIPPED);
        }
    }
    /* Vary only red across frames. Green at black must never fire flash. */
    struct pre_watch watch={0};
    v=(struct meter_raster){3934,1265,0,0,1920,1080,14,14};
    for (unsigned i=0;i<5;i++)
    {
        unsigned r=2048+(i&3), g=i==4 ? 12000 : 2048;
        for (unsigned y=0;y<v.height;y++)
            for (unsigned x=0;x<v.width/8;x++)
            {
                uint16_t *p=(uint16_t *)raw+y*(v.pitch/2)+x*7;
                p[0]=(r<<2)|(g>>12);
                p[1]=g<<4;
            }
        MP(pre_event(&watch,(uint16_t *)raw,&v,i*40000,3)==(i==4));
    }
    return 0;
}
#ifndef EMBEDDED_TEST
#include <string.h>
static uint32_t image[6156*2166/4];
int main(void){memset(image,255,sizeof image);return packed_tests(image);}
#endif
