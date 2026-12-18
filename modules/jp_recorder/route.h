/* Only while both paths are reserved. No DMA Start. */
#define R0_DMA 0xd0026800u
#define W0_DMA 0xd0058400u
#define RAB 0xd0013000u
#define IN0 0xd00050ecu
#define OUT0 0xd0005014u
#define CORE0 0xd0100000u
#define ROWS0 1440u
static const unsigned route_regs[]={
 R0_DMA+4,R0_DMA+8,R0_DMA+12,R0_DMA+16,R0_DMA+20,R0_DMA+24,R0_DMA+28,R0_DMA+32,
 W0_DMA+4,W0_DMA+8,W0_DMA+12,W0_DMA+16,W0_DMA+20,W0_DMA+24,W0_DMA+28,W0_DMA+32,
 IN0,OUT0,RAB+0x50,RAB+0x64,RAB+0x68,R0_DMA+0xd0,R0_DMA+0xd8,RAB+0x9c,RAB+0x98,RAB+0x60
};
#define NREG (sizeof(route_regs)/sizeof(route_regs[0]))
#ifdef REPLAY_FORMATTER
#define ACTIVE_REGS NREG
#elif defined(LOCAL_FORMATTER)
#define ACTIVE_REGS 23u
#else
#define ACTIVE_REGS 18u
#endif
#ifdef SPLIT
#define MIRROR(a) (0x40d6c000u+((a)&0xfffffu))
#else
#define MIRROR(a) (a)
#endif
static unsigned saved[ACTIVE_REGS];
static unsigned route(unsigned src,unsigned dst){
    const unsigned cfg[NREG]={
        0,src,0,((ROWS0-1)<<16)|7168,7168,266,0u-7434*(ROWS0-1),0,
        1,dst,256,512,65534,0,0,0,0x202,5,0x1e,0xe08,((ROWS0-1)<<16)|4095,0x100,0x0020,0,0,0x80000000
    };
    unsigned mismatch=0;
    for(unsigned i=0;i<ACTIVE_REGS;i++)saved[i]=READ(MIRROR(route_regs[i]));
#ifdef REPLAY_FORMATTER
    *U(RAB+0x60)=0x80000000;
#endif
    for(unsigned i=0;i<ACTIVE_REGS&&i<NREG-1;i++)*U(MIRROR(route_regs[i]))=*U(route_regs[i])=cfg[i];
    for(unsigned i=0;i<ACTIVE_REGS;i++)if(READ(MIRROR(route_regs[i]))!=cfg[i])mismatch|=1u<<i;
    return mismatch;
}
static void restore_route(void){
    for(unsigned i=0;i<ACTIVE_REGS;i++)*U(MIRROR(route_regs[i]))=*U(route_regs[i])=saved[i];
}
