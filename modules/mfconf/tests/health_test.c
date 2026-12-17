#include "../record_health.h"

static int health_test(void)
{
    struct canon_health m={0};
    struct canon_sample v={.ms=0u-500,.drive='A',.bytes=0xffffffffULL-1000,.usage=35};
    canon_note(&m,v,1,1000000000);
    if (canon_seconds(&m)!=-1) return 111;
    for (int i=0;i<4;i++){
        v.ms+=250; v.bytes+=12500000; v.frames+=6; v.usage+=10;
        canon_note(&m,v,1,1000000000);
    }
    if (canon_seconds(&m)!=19 || m.peak10!=4000 || m.peak_usage!=75) return 112;
    v.index++; v.ms+=250; v.bytes=1024; v.frames=0;
    canon_note(&m,v,1,1000000000);
    if (m.splits!=1 || m.have_rate || m.remaining!=950000000) return 113;
    v.ms+=1250; v.bytes+=12500000;
    canon_note(&m,v,1,70000000);
    if (canon_seconds(&m)!=7 || m.rate10!=800 || m.peak10!=4000) return 114;
    v.ms+=250; v.bytes=1;
    canon_note(&m,v,0,0);
    if (m.have_rate || m.interruptions!=1 || m.have_space) return 115;
    v.ms+=1000; v.bytes+=1000000;
    canon_note(&m,v,0,0);
    if (canon_seconds(&m)!=-1 || m.rate10!=80) return 116;
    v.ms+=3000;
    canon_note(&m,v,1,0);
    if (m.interruptions!=2 || m.have_rate) return 117;
    canon_gap(&m); canon_gap(&m);
    if (m.interruptions!=3 || m.base) return 118;

    struct burst_health b={0};
    struct seq_sample s={.drive='A',.folder=101,.file=55,.ms=0u-200};
    burst_note(&b,s,10);
    for (int i=0;i<3;i++){
        s.file++; s.ms+=150; burst_note(&b,s,9-i);
    }
    if (b.count!=3 || b.first_file!=56 || b.low!=7 || b.last.ms-b.start!=300) return 119;
    s.ms+=450; burst_note(&b,s,10);
    if (!b.recovered || b.refill!=450) return 120;
    s.ms+=2000; s.file+=3; burst_note(&b,s,5);
    if (b.count!=3 || b.jumps!=1 || b.first_file!=59 || b.recovered) return 121;
    s.drive='B'; burst_note(&b,s,12);
    if (!b.interrupted) return 122;
    s.file++; s.ms+=100; burst_note(&b,s,11);
    if (b.interrupted || b.high!=12 || b.count!=1) return 123;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){return health_test();}
#endif
