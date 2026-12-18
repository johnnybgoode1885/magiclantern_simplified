static void reader(unsigned p){
    words[p][0]=READ(R0_DMA);words[p][1]=READ(R0_DMA+8);words[p][2]=READ(R0_DMA+0x30);
}
static void core(unsigned p){
    words[p][0]=READ(CORE0);words[p][1]=READ(CORE0+0x44);words[p][2]=READ(CORE0+0x20);
}
static int trial(unsigned D){
    unsigned cc=READ(MIRROR(RAB+0xcc)),sel=READ(MIRROR(RAB+0x98)),rst=READ(MIRROR(RAB+0x60));
    unsigned oldr=READ(MIRROR(R0_DMA)),oldw=READ(MIRROR(W0_DMA));
    words[47][0]=cc;words[47][1]=sel;words[47][2]=rst;
    reader(40);observe(41);core(42);
    if(sel!=2||cc>1||READ(MIRROR(RAB+0xc8))||READ(MIRROR(RAB+0xc0))||
       READ(MIRROR(RAB+0x48))||READ(0x4580)||!defaults0()||words[40][0]||words[40][2]||
       words[41][0]||words[41][2]||words[42][0]!=0x1010000||words[42][1]||
       words[41][1]!=(D&0x3fffffff)||words[40][1]!=0x6234710||
       READ(MIRROR(R0_DMA+36))||READ(MIRROR(R0_DMA+40))||
       READ(MIRROR(W0_DMA+36))||READ(MIRROR(W0_DMA+40))||
       READ(0xd0026900)||READ(0xd0026200)||READ(0xd0120000)&1||
       READ(0xfe1589f0)!=0xfe157729||READ(0xfe1589fc)!=0x10578)return 0;
    *U(D)=0;*U(D+OUTMAX)=0x11223344;
    unsigned rc=install0();
    if(rc||!installed0()||events0[0]||events0[1]){
        if(READ(0x20420)==0xfe157729)remove0();
        return 0;
    }
    dma_write(RAB+0x60,0x80000000);
    for(unsigned i=18;i<21;i++)dma_write(route_regs[i],READ(MIRROR(route_regs[i])));
    dma_write(RAB+0x98,0);
    dma_write(W0_DMA,1);
    dma_write(RAB+0xc0,1);dma_write(RAB+0xcc,cc|1);
    dma_write(RAB+0x48,3);dma_write(RAB+0x60,0);
    unsigned t=get_us_clock();
    ((void(*)(unsigned))0xfe158541)(0);
    core(43);
    if(!events0[1])dma_write(R0_DMA,1);
    while(!events0[0]&&!events0[1]&&(unsigned)get_us_clock()-t<65000){}
    words[48][0]=get_us_clock()-t;words[48][1]=events0[0];words[48][2]=events0[1];
    reader(44);observe(45);core(50);
    if(READ(R0_DMA+0x30))dma_write(R0_DMA,4);
    dma_write(R0_DMA,0);
    dma_write(W0_DMA+4,7);
    t=get_us_clock();
    while(!READ(W0_DMA+0x30)&&(unsigned)get_us_clock()-t<10000){}
    observe(51);
    if(READ(W0_DMA+0x30))dma_write(W0_DMA,4);
    dma_write(W0_DMA,0);
    dma_write(RAB+0x60,0x80000000);dma_write(RAB+0x48,0);dma_write(RAB+0xc0,0);
    *U(CORE0+0x40)=0;
    *U(CORE0)=0x80000000;
    t=get_us_clock();
    while((READ(CORE0)&0x80000000)&&(unsigned)get_us_clock()-t<1000){}
    core(52);reader(53);observe(54);
    words[56][0]=values0[0];words[56][1]=values0[1];words[56][2]=READ(D);
    words[57][0]=READ(D+OUTMAX);words[57][1]=READ(D+OUTMAX-4);words[57][2]=READ(0x20420);
    if(words[53][0]||words[54][0]||words[53][2]||words[54][2]||
       (words[52][0]&0x80000001)||words[52][1])return -1;
    remove0();
    dma_write(RAB+0xcc,cc);dma_write(RAB+0x98,sel);dma_write(RAB+0x60,rst);
    *U(MIRROR(R0_DMA))=oldr;*U(MIRROR(W0_DMA))=oldw;
    if(!defaults0()||READ(D+OUTMAX)!=0x11223344)return -1;
    return events0[1]==1&&!events0[0]&&((values0[1]+1)&~1u)==words[51][1]-(D&0x3fffffff)&&words[51][2]==4&&(READ(D)&65535)==0xd8ff;
}
