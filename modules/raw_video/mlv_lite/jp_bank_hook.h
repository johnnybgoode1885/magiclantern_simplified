/* Recorder-resident, one conditional address for the normally suppressed
 * request. Never replace Pepper (+70), the alternate (+74) or the other
 * phase. The original table and request are restored before returning. */
static unsigned jp_table[18];
static volatile unsigned jp_armed,jp_claimed,jp_running,jp_conflict,jp_seen;
static volatile unsigned jp_high;
#define JP_TABLE 0xfede36e4u
#define JP_SLOT 0x842cu
static unsigned jp_published(void)
{
    unsigned p=READ(0x18c30);
    if(p<0x40004000 || p>0x5ffffee8 || (p&3) || p!=READ(0x13620))return 0;
    return p;
}
static int jp_hook(void *arg)
{
    volatile unsigned *p=arg;
    unsigned irq=cli();
    jp_running++;
    unsigned target=0;
    if(jp_armed && READ(JP_SLOT)==(unsigned)(uintptr_t)jp_table &&
       (uintptr_t)arg==0x4765c &&
#ifdef JP_QUEUE
       p[0x70/4]==(jp_high<0x60000000?0x761a8000:0x43b50000) &&
#else
       p[0x70/4]==0x43b50000 &&
#endif
       p[0x7c/4]==0x46201988 && READ(0x13650)==1 && READ(0x56a34)==8 &&
       READ(0x13658)==4248 && READ(0x1365c)==2214 &&
       READ(0x40d92410)==0x08a41d0a && READ(0x40da324c)==32 &&
       !RECORDING_STATE && lv && !ml_shutdown_requested){
        target=jp_high;
        jp_armed=0;
        jp_claimed=1;
        *U(JP_SLOT)=JP_TABLE;
        p[0x7c/4]=target;
    }
    sei(irq);
    int rc=canon_bayer_raw_update(arg);
    irq=cli();
    if(target){
        if(p[0x7c/4]==target)p[0x7c/4]=0x46201988;
        else jp_conflict=1;
        unsigned published=jp_published();
        if(published)jp_seen=READ(published+0x110);
    }
    jp_running--;
    sei(irq);
    return rc;
}
static int jp_arm(unsigned target)
{
    if(
#ifdef JP_QUEUE
       !((target>=0x40010000 && target<=0x5ef00000) ||
         (target>=0x60010000 && target<=0x7ef00000)) ||
#else
       target<0x60010000 || target>0x7ef00000 ||
#endif
       (target&63) ||
       READ(JP_TABLE+48)!=0xfe20bbf3)return 0;
    unsigned irq=cli();
    int ok=!jp_running && !jp_armed && READ(JP_SLOT)==JP_TABLE;
    if(ok){
        for(unsigned i=0;i<18;i++)jp_table[i]=READ(JP_TABLE+i*4);
        jp_table[12]=(unsigned)(uintptr_t)jp_hook;
        jp_high=target;
        jp_seen=jp_conflict=jp_claimed=0;
        jp_armed=1;
        __asm__ volatile("":::"memory");
        *U(JP_SLOT)=(unsigned)(uintptr_t)jp_table;
    }
    sei(irq);
    return ok;
}
static int jp_detach(void)
{
    unsigned irq=cli();
    jp_armed=0;
    if(READ(JP_SLOT)==(unsigned)(uintptr_t)jp_table)*U(JP_SLOT)=JP_TABLE;
    int ok=READ(JP_SLOT)==JP_TABLE && !jp_running && !jp_conflict;
    sei(irq);
    return ok;
}
