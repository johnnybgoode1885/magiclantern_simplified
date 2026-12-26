#include "../pcm_monitor.h"
static int pcm_test(void)
{
    struct pcm_monitor m={0};
    int16_t ring[]={32767,32,33,-32768};
    if (pcm_poll(&m,ring,8,6,8,8,0)) return 201;
    m.enabled=1;
    if (pcm_poll(&m,ring,8,6,8,5,1)!=4 || m.rails!=2 || m.peak!=32768) return 202;
    if (pcm_poll(&m,ring,8,6,8,8,2)!=4 || m.longest!=1 || m.quiet) return 203;
    if (pcm_poll(&m,ring,8,6,8,8,3) || m.samples!=4 || m.last_ms!=2) return 204;
    pcm_release(&m,6);
    if (m.ahead!=2 || pcm_poll(&m,ring,8,4,4,8,4)!=2 || m.rails!=3) return 205;
    pcm_release(&m,8);
    if (m.ahead || m.skipped!=2 || pcm_hold(&m)) return 206;
    if (pcm_db(0)!=-60 || pcm_db(16384)!=-6 || pcm_db(32767)) return 207;
    int16_t silence[100]={0};
    pcm_samples(&m,ring,1);
    for (int i=0;i<960;i++) pcm_samples(&m,silence,100);
    if (m.quiet!=96000 || pcm_hold(&m)!=32767 || m.latest) return 208;
    for (int i=0;i<720;i++) pcm_samples(&m,silence,100);
    if (pcm_hold(&m) || m.longest!=168000 || m.peak!=32768) return 209;
    struct pcm_monitor left={.enabled=1},right={0};
    if (pcm_poll_input(&left,&right,ring,8,4,8,7,5)!=4 ||
        left.peak!=33 || right.peak!=32768 || left.rails || right.rails!=1) return 210;
    if (pcm_poll_input(&left,&right,ring,8,4,8,4,6)!=4 ||
        left.peak!=32767 || left.rails!=1 || right.quiet!=1 || right.samples!=2) return 211;
    pcm_release_input(&left,&right,12);
    if (left.skipped!=1 || right.quiet || left.ahead || pcm_hold(&right)) return 212;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void) { return pcm_test(); }
#endif
