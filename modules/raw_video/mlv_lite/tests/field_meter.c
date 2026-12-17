#include "../meter_delivery.h"
#define FIELD_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static uint32_t field_now(void){return 50000;}
static int field_test(uint32_t *frame)
{
    static struct fhd_meter m;
    FIELD_CHECK(meter_clip100(0,5184)==0 && meter_clip100(1,5184)==2);
    FIELD_CHECK(meter_clip100(2592,5184)==5000 && meter_clip100(5184,5184)==10000);
    for (unsigned y=0;y<774;y++)
        for (unsigned x=0;x<912;x++)
        {
            unsigned g=x<456?0:16383;
            frame[y*912+x]=y&1 ? (8192u<<16)|g : (g<<16)|2048;
        }
    for (int mode=METER_PREVIEW; mode<=METER_BANDS; mode++)
    {
        FIELD_CHECK(meter_read(&m,frame,0,field_now,mode));
        FIELD_CHECK(m.clipped[1]==648 && !m.clipped[0] && !m.clipped[2]);
        if (mode==METER_PARADE)
        {
            for (int x=0; x<16; x++)
            {
                FIELD_CHECK(m.cells[23][x]==255);
                FIELD_CHECK(m.cells[x<8?26:0][x+16]==255);
                FIELD_CHECK(m.cells[13][x+32]==255);
            }
        }
        else
        {
            FIELD_CHECK(meter_preview_count(&m)==5184);
            FIELD_CHECK(m.clipped_quads==2592 && m.cells[0][0]==0 && m.cells[26][47]==255);
            FIELD_CHECK(meter_preview_ink(255,0)==79 && meter_preview_ink(128,0)==38);
            FIELD_CHECK(meter_preview_ink(15,1)==11 && meter_preview_ink(16,1)==5);
            FIELD_CHECK(meter_preview_ink(32,1)==6 && meter_preview_ink(64,1)==15);
            FIELD_CHECK(meter_preview_ink(96,1)==14);
        }
    }
    /* One red-only clip must not be averaged away. */
    frame[24*912+4]=16383;
    FIELD_CHECK(meter_read(&m,frame,0,field_now,METER_PREVIEW));
    FIELD_CHECK(m.clipped_quads==2593 && m.cells[0][0]==128);
    FIELD_CHECK(meter_read(&m,frame,0,field_now,METER_WAVE) && !m.flat_peak);
    return 0;
}
#ifndef EMBEDDED_TEST
static uint32_t frame[912*774];
int main(void){return field_test(frame);}
#endif
