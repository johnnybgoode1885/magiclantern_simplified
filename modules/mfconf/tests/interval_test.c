#include "../interval_review.h"
static int interval_test(void)
{
    struct photo_sequence s;
    struct seq_sample v={.drive='A',.folder=101,.file=100,.tv=80,.av=32,.iso=72,.ms=0u-500};
    struct interval_review r={.fps=25};
    seq_begin(&s,v,6,1000);
    for (int i=0;i<6;i++)
    {
        v.file++;
        if (i) v.ms+=i==3 ? 1600 : 1000;
        if (i==1) v.tv-=8;
        if (i==2) { v.tv+=8; v.iso+=8; }
        if (i==3) v.av=0;
        if (i==4) v.av=32;
        seq_observe(&s,v);
        interval_note(&r,&s);
        if (i==1 && interval_eta(&r,&s)!=4) return 231;
        if (i==3 && interval_eta(&r,&s)!=3) return 232;
    }
    if (interval_eta(&r,&s) || interval_drift(&r,&s)!=600 || r.late!=1) return 233;
    if (r.pairs!=3 || r.jump!=8 || r.file!=102 || r.shortest!=1000 || r.longest!=1600) return 234;
    s.count=2; s.state=SEQ_GAP; r.elapsed=950;
    if (interval_eta(&r,&s) || interval_drift(&r,&s)!=-50) return 235;
    s.interval_ms=0;
    interval_note(&r,&s);
    if (r.elapsed!=950) return 236;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){return interval_test();}
#endif
