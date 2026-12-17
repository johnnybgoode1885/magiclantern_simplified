#include "../scene_watch.h"
#include "../series_cue.h"

static int scene_test(uint8_t *image)
{
    static struct scene_grid g;
    static struct scene_watch s;
    for (int i=0;i<506*1856;i++) image[i]=80;
    if (scene_read(&g,image,900,506,1800) || scene_read(&g,image,900,480,1856) ||
        !scene_read(&g,image,900,475,1856)) return 92;
    if (scene_note(&s,&g,475,0,8,0u-50)) return 93;
    for (int i=0;i<SCENE_N;i++) g.y[i]+=10;
    if (!scene_note(&s,&g,475,0,8,50) || s.change!=10 || s.peak || s.active!=2) return 94;
    for (int y=8;y<16;y++) for (int x=12;x<24;x++) g.y[y*SCENE_W+x]+=120;
    if (!scene_note(&s,&g,475,0,8,150) || s.change || s.peak!=120 ||
        s.hot!=5 || s.motion[0] || s.active!=1 || s.events!=1) return 95;
    if (scene_note(&s,&g,475,0,8,250) || s.steady_ms) return 96;
    if (scene_note(&s,&g,475,1,8,350)) return 97;
    g.y[10*SCENE_W+16]=0;
    for (int i=1;i<=10;i++)
    {
        g.y[0]^=1;
        if (!scene_note(&s,&g,475,1,8,350+100*i) || s.active) return 98;
    }
    if (s.steady_ms!=1000 || s.longest!=1000) return 99;
    if (scene_note(&s,&g,475,1,8,1900) || s.valid || s.steady_ms) return 100;
    if (scene_note(&s,&g,506,1,8,2000) || s.valid) return 101;
    struct photo_sequence seq={.state=SEQ_ACTIVE,.goal=5};
    struct series_review r=series_begin(5,8,104,32,72);
    unsigned expected[]={104,112,96,120,88};
    for (unsigned i=0;i<5;i++)
    {
        struct series_cue c=cue_at(&seq,&r,0);
        if (c.next!=expected[i] || c.missing!=5-i) return 102;
        series_note(&r,(struct seq_sample){.tv=c.next,.av=32,.iso=72},1);
    }
    if (cue_next(&r)) return 103;
    seq.count=2; seq.interval_ms=1000; seq.recent[0].ms=0u-500;
    struct series_cue a=cue_at(&seq,&r,25),b=cue_at(&seq,&r,850);
    if (a.tenths!=5 || a.late || b.tenths!=3 || !b.late) return 104;
    seq.state=SEQ_GAP;
    if (cue_at(&seq,&r,850).late) return 105;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){static uint8_t frame[506*1856];return scene_test(frame);}
#endif
