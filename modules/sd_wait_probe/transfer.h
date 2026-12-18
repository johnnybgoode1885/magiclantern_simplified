/* Read-only 5D4.133 RAM samples. Check known DryOS event layout and task
 * stack bounds. Save only timing and matches against fixed driver sites. */
#ifndef MENU_TEST
static unsigned sdword(unsigned a){return *(const volatile uint32_t *)(uintptr_t)a;}
#endif
static unsigned sdrows[400],sdcount,sdnext;
static unsigned sdphase(void)
{
    unsigned base=sdword(0x4a54);
    if(base<0x2e0000 || base>=0x300000 || (base&3))return 0;
    unsigned event=base+240;
    if(sdword(event+12)!=0xfef2594d || (sdword(event+20)&255)!=2)return 0;
    unsigned task=sdword(event);
    if(task<0x2d0000 || task>=0x300000 || (task&3))return 0;
    if(sdword(task+48)!=task || sdword(task+20)!=event ||
       ((sdword(task+76)>>8)&255)!=2)return 0;
    unsigned lo=sdword(task+28), size=sdword(task+32), sp=sdword(task+24);
    if(lo<0x100000 || lo>0x0ffe0000 || size<256 || size>0x10000 ||
       sp<lo || sp>lo+size-144 || (sp&3))return 0;
    unsigned flags=1;
    if(sdword(sp+4)==3)flags|=2;
    if(sdword(sp+36)==0x80002223)flags|=4;
    if(sdword(sp+108)==0xfe3b0b95)flags|=8;
    if(sdword(sp+140)==0xfe3b15f1)flags|=16;
    if(sdword(task+24)!=sp || sdword(task+20)!=event || sdword(event)!=task)return 0;
    return flags;
}
static void sd_sample(unsigned ms)
{
    if(sdcount<400)sdrows[sdcount++]=(ms<<5)|sdphase();
}
static void sd_page(uint32_t out[4])
{
    for(int j=0;j<4;j++)out[j]=sdnext<sdcount?sdrows[sdnext++]:0;
}
