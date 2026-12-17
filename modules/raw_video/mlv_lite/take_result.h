#ifndef TAKE_RESULT_H
#define TAKE_RESULT_H
/* The first and last saved frames are both part of the clip. Include
 * timestamp gaps, but exclude arming, discarded history and card drain. */
static unsigned result_cs(const struct clip_clock *c,unsigned saved)
{
    if (!saved) return 0;
    uint64_t us=c->frames==saved && !c->invalid ?
        c->elapsed+c->period : (uint64_t)saved*c->period;
    return (unsigned)((us+5000)/10000);
}
static unsigned result_total(unsigned captured,unsigned origin)
{
    return captured>=origin ? captured-origin : 0;
}
static void take_result(char *dst,unsigned size,const struct clip_clock *c,
                        unsigned saved,unsigned total,unsigned kbps)
{
    unsigned t=result_cs(c,saved);
    snprintf(dst,size,"%u/%u saved  %02u:%02u.%02u  %u.%u MB/s",
             saved,total,t/6000,t/100%60,t%100,kbps/1000,kbps/100%10);
}
#endif
