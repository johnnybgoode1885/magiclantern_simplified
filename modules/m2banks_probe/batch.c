/* 5D4 1.3.3. Passive sampling only. No callbacks or writes to camera state. */
#include "dryos.h"
#include "propvalues.h"
extern int lv_paused;
#ifndef READ
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
#define SH 0x40d6c000u
enum { SAMPLES=120, STRIDE=5, ROWS=1+SAMPLES*STRIDE };
const uint32_t rawprobe_abi=1;
static uint32_t report[ROWS][3];
static unsigned cursor;

static int idle(void)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE &&
        video_mode_fps==25 && video_mode_resolution==3 && !video_mode_crop &&
        lv_dispsize==1 && READ(0x842c)==0xfede36e4 && READ(0x1362c)==11 &&
        READ(0x9fe8)==SH && READ(0x13658)==4248 && READ(0x1365c)==2214 &&
        READ(SH+0x58010)==0x0875180c;
}

static int sample(uint32_t r[][3], unsigned start)
{
    if(!idle()) return 1;
    uint32_t p=READ(0x13620);
    if(p!=READ(0x18c30) || p<0x40004000 || p>0x5ffffee8 || (p&3)) return 2;
    r[0][0]=(unsigned)get_ms_clock()-start;
    r[0][1]=READ(0x47704);
    r[0][2]=READ(0x13650);
    r[1][0]=READ(0x476cc);
    r[1][1]=READ(0x476d0);
    r[1][2]=READ(0x476d8);
    r[2][0]=READ(p+0x110);
    r[2][1]=READ(p+0x114);
    r[2][2]=READ(0x4763c);
    r[3][0]=READ(SH+0x58008);
    r[3][1]=READ(SH+0x26408);
    r[3][2]=READ(SH+0x26410);
    r[4][0]=READ(0xd0026400);
    r[4][1]=READ(0xd0026408);
    /* A bracket catches torn snapshots, not an event boundary or DMA completion. */
    r[4][2]=idle() && p==READ(0x13620) && p==READ(0x18c30) &&
        r[0][1]==READ(0x47704) && r[0][2]==READ(0x13650) &&
        r[1][0]==READ(0x476cc) && r[1][1]==READ(0x476d0) &&
        r[1][2]==READ(0x476d8) && r[2][0]==READ(p+0x110) &&
        r[2][1]==READ(p+0x114) && r[2][2]==READ(0x4763c) &&
        r[3][2]==READ(SH+0x26410);
    return 0;
}

void rawprobe_run(uint32_t out[4])
{
    if(!cursor) {
        unsigned start=get_ms_clock();
        report[0][1]=0;
        for(unsigned i=0;i<SAMPLES;i++) {
            int err=sample(&report[1+i*STRIDE],start);
            report[0][0]=err;
            if(err) break;
            report[0][1]++;
            msleep(10);
            if((unsigned)get_ms_clock()-start>2200) {
                report[0][0]=3;
                break;
            }
        }
        report[0][2]=(unsigned)get_ms_clock()-start;
    }
    out[0]=0x4d420000u|cursor;
    memcpy(out+1,report[cursor],12);
    if(++cursor==ROWS) cursor=0;
}
