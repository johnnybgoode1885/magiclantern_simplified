/* Read-only 5D4.133 stack sampling. Optional SD bus observation requires a live writer. Check known DryOS event layout and task
 * stack bounds. Do not poll when idle or acknowledge IRQs. */
#ifndef MENU_TEST
static unsigned sdword(unsigned a){return *(const volatile uint32_t *)(uintptr_t)a;}
#endif
static unsigned sdrows[1024][4],sdcount,sdnext,sdreads;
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
       sp<lo || sp>lo+size-232 || (sp&3))return 0;
    unsigned flags=1;
    if(sdword(sp+4)==3)flags|=2;
    if(sdword(sp+36)==0x80002223)flags|=4;
    if(sdword(sp+108)==0xfe3b0b95)flags|=8;
    if(sdword(sp+140)==0xfe3b15f1)flags|=16;
    if(sdword(task+24)!=sp || sdword(task+20)!=event || sdword(event)!=task)return 0;
    if(flags!=31 || sdcount>=1024)return flags;
    unsigned target=sdword(sp+160),timeout=sdword(sp+156),slot=sdword(sp+152);
    unsigned previous=sdword(sp+124),loops=sdword(sp+120),caller=sdword(sp+196);
    if(slot!=0 || !target || target>65535 || previous>65535 || loops>=target ||
       sdword(sp+128)!=target || sdword(sp+136)!=0x60080 ||
       caller!=0xfe3aad0b || timeout!=1000 ||
       sdword(task+24)!=sp || sdword(task+20)!=event || sdword(event)!=task)return flags;
    unsigned *r=sdrows[sdcount];
    r[1]=target|(previous<<16);
#ifdef OBSERVE_SD_BUS
    /* Same fixed, non-FIFO read sites as the Canon progress check, bus
     * voltage check and polling path. No writes, no arbitrary offsets. */
    unsigned cmd=sdword(sp+172),arg=sdword(sp+176),ret=sdword(sp+228);
    if(!((cmd==25 && ret==0xfe3ae597) || (cmd==24 && ret==0xfe3ae3bd)) ||
       sdword(task+24)!=sp || sdword(task+20)!=event || sdword(event)!=task)
    {r[1]=0;return flags;}
    if(sdreads>=1024){r[1]=0;return flags;}
    sdreads++;
    unsigned blocks=sdword(0xc8060080)&65535;
    unsigned bus=sdword(0xc80600d4);
    unsigned status=sdword(0xc8060010)&0x80338073;
    if(sdword(task+24)!=sp || sdword(task+20)!=event || sdword(event)!=task)
    {r[1]=0;return 0;}
    r[2]=blocks|((bus&15)<<16)|((bus>>31)<<20)|((loops&255)<<24);
    /* Record only the address phase, never the sector address. */
    r[3]=status|((arg%192)<<7)|((cmd==25)<<22);
#else
    r[2]=loops|(timeout<<16);
    r[3]=caller;
#endif
    return flags;
}
static void sd_sample(unsigned ms)
{
    if(sdcount>=1024)return;
    unsigned f=sdphase();
    if(sdrows[sdcount][1])sdrows[sdcount++][0]=(ms<<5)|f;
}
static void sd_page(uint32_t out[4])
{
    for(int j=0;j<4;j++)out[j]=sdnext<sdcount?sdrows[sdnext][j]:0;
    if(sdnext<sdcount)sdnext++;
}
