#include "../ovf_watch.h"
#include "../series_review.h"
static int review_test(void)
{
    struct ovf_watch w={0};
    ovf_sample(&w,1,1,1,0);
    if (w.presses) return 211;
    ovf_sample(&w,1,0,0,0);
    ovf_sample(&w,1,1,0,0u-80);
    ovf_sample(&w,1,1,1,0u-30);
    if (w.hits) return 212;
    ovf_sample(&w,1,1,1,20);
    ovf_sample(&w,1,1,1,400);
    ovf_sample(&w,1,1,1,460);
    if (w.first!=50 || w.hits!=1 || w.longest!=60 || w.locks!=2) return 213;
    ovf_sample(&w,0,0,0,0);
    ovf_sample(&w,1,1,1,500);
    ovf_sample(&w,1,0,0,0);
    ovf_sample(&w,1,1,0,600);
    if (w.presses!=2 || w.hits!=1 || w.locks || w.longest) return 214;
    struct seq_sample v={.tv=80,.av=32,.iso=72};
    for (unsigned goal=3;goal<=7;goal+=2)
    {
        struct series_review r=series_begin(goal,16,80,32,72);
        for (unsigned i=goal;i;i--)
        {
            v.tv=80-16*(goal/2)+16*(i-1);
            series_note(&r,v,1);
        }
        if (series_covered(&r)!=goal || r.changes || r.high-r.low!=16*(goal-1)) return 215;
        series_note(&r,v,1);
        v.tv++;
        series_note(&r,v,0);
        if (r.duplicates!=1 || r.missed!=1 || r.changes!=DRIFT_WB || !r.auto_wb) return 216;
    }
    struct series_review t=series_begin(10,0,0,0,0);
    series_note(&t,v,1);
    v.tv++; v.av++; v.iso++;
    series_note(&t,v,1);
    if (t.changes!=(DRIFT_AV|DRIFT_ISO|DRIFT_TV) || t.high-t.low!=1) return 217;
    v.iso=0;
    series_note(&t,v,1);
    if (!t.unknown || !series_begin(3,8,0,0,0).outside) return 218;
    t=series_begin(10,0,0,0,0);
    series_note(&t,v,1); /* unknown ISO must not seed an artificial zero */
    v=(struct seq_sample){.tv=80,.av=32,.iso=72};
    series_note(&t,v,1);
    if (t.unknown!=1 || t.low!=40 || t.high!=40) return 219;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void) { return review_test(); }
#endif
