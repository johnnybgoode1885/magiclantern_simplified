static void reader(unsigned p){
    words[p][0]=READ(R0_DMA);words[p][1]=READ(R0_DMA+8);words[p][2]=READ(R0_DMA+0x30);
}
static void core(unsigned p){
    words[p][0]=READ(CORE0);words[p][1]=READ(CORE0+0x44);words[p][2]=READ(CORE0+0x20);
}
static int trial(unsigned D,unsigned B){
    unsigned cc=READ(MIRROR(RAB+0xcc)),sel=READ(MIRROR(RAB+0x98)),rst=READ(MIRROR(RAB+0x60));
    unsigned oldr=READ(MIRROR(R0_DMA)),oldw=READ(MIRROR(W0_DMA));
    words[47][0]=cc;words[47][1]=sel;words[47][2]=rst;
    reader(40);observe(41);core(42);
    if(sel!=2||cc>1||READ(MIRROR(RAB+0xc8))||READ(MIRROR(RAB+0xc0))||
       READ(MIRROR(RAB+0x48))||READ(0x4580)||!defaults0()||words[40][0]||words[40][2]||
       words[41][0]||words[41][2]||words[42][0]!=0x1010000||words[42][1]||
       words[41][1]!=(D&0x3fffffff)||words[40][1]!=(feed&0x3fffffff)||
       READ(MIRROR(R0_DMA+36))||READ(MIRROR(R0_DMA+40))||
       READ(MIRROR(W0_DMA+36))||READ(MIRROR(W0_DMA+40))||
       READ(0xd0026900)||READ(0xd0026200)||READ(0xd0120000)&1||
       READ(0xfe1589f0)!=0xfe157729||READ(0xfe1589fc)!=0x10578)return 0;
    *U(D)=0;*U(D+OUTMAX)=0x11223344;
    words[37][0]=ram(0xd7e000);words[37][1]=ram(0xda31f0);words[37][2]=ram(0xda3b18);
    words[38][0]=READ(0xd0030108);words[38][1]=ram(0xd9c110);words[38][2]=ram(0xda31fc);
    if(words[37][0]!=0x80000000||words[37][1]!=0x80000000||words[37][2]!=0x80000000||
       words[38][0]!=((B&0x3fffffff)+0x1000)||words[38][2]!=32||READ(0xd0030100)||READ(0xd0030130))return 0;
    unsigned prev=ram(0xdc4c08),edge=get_us_clock(),last=edge,now=edge;
    do {
        unsigned cur=ram(0xdc4c08);
        now=get_us_clock();
        if(now-edge>=120000)return 0;
        if(prev!=cur)words[35][2]=now-last;
        if(prev!=cur&&now-last<4300){prev=cur;break;}
        prev=cur;last=now;
    }while(1);
    if(!parked()||((unsigned)get_us_clock()-last)>4400)return 0;
    words[35][0]=prev;words[35][1]=now;words[35][2]=now-last;
    if(ram(0xd92208)!=(output_addr&0x3fffffff)||ram(0xd71208)!=82||
       ram(0xd710f0)!=0x203||ram(0x1aca374)!=0x1c34571||ram(0x1ac2de4)!=44||count)return 0;
    unsigned rc=install0();
    if(rc||!installed0()||events0[0]||events0[1]){
        if(READ(0x20420)==0xfe157729)remove0();
        return 0;
    }
    dma_write(RAB+0x60,0x80000000);
    for(unsigned i=18;i<21;i++)dma_write(route_regs[i],READ(MIRROR(route_regs[i])));

    dma_write(W0_DMA,1);
    dma_write(RAB+0xc0,1);dma_write(RAB+0xcc,cc|1);
    dma_write(RAB+0x48,3);dma_write(RAB+0x60,0);
    unsigned t=get_us_clock();
    words[34][2]=t-now;
    ((void(*)(unsigned))0xfe158541)(0);
    core(43);
    unsigned start=t;
    if(!events0[0]&&!events0[1]){
        launched=words[31][0]=1;
        dma_write(R0_DMA,1);
        ((void(*)(void))0xfe55e641)();
        words[34][0]=get_us_clock()-start;
    }
    if(launched){
        unsigned cpu=get_us_clock();
        words[16][0]=entropy8((void*)(feed&0x3fffffff),(void*)scratch,(void*)0xfeb53fc0);
        words[16][1]=get_us_clock()-cpu;
        words[16][2]=get_us_clock()-start;
    }
    while(!events0[0]&&!events0[1]&&(unsigned)get_us_clock()-t<65000){}
    words[48][0]=stamp0?stamp0-start:0;words[48][1]=events0[0];words[48][2]=events0[1];
    reader(44);observe(45);core(50);
    /* Snapshot the other writer before terminating writer 19. */
    words[14][0]=READ(0xd0026200);words[14][1]=READ(0xd0026208);words[14][2]=output_addr&0x3fffffff;
    words[15][0]=count;words[15][1]=get_us_clock()-start;words[15][2]=READ(0xd0120000);
    if(READ(R0_DMA+0x30))dma_write(R0_DMA,4);
    dma_write(R0_DMA,0);
    dma_write(W0_DMA+4,7);
    t=get_us_clock();
    while(!READ(W0_DMA+0x30)&&(unsigned)get_us_clock()-t<10000){}
    observe(51);
    if(READ(W0_DMA+0x30))dma_write(W0_DMA,4);
    dma_write(W0_DMA,0);
    words[34][1]=get_us_clock()-start;
    for(unsigned j=0;j<20&&words[31][0]&&!count;j++)msleep(10);
    words[31][1]=count;words[31][2]=count?stamp-start:0;
    unsigned addr=rec&0x3fffffff;
    if(count==1&&!(rec&0x80000003u)&&addr>=4096&&addr<=0x3ffffff4){
        words[32][0]=ram(addr);words[32][1]=ram(addr+4);words[32][2]=READ(output_addr);
    }
    words[33][0]=READ(0xd0120000);words[33][1]=READ(0xd0026200);words[33][2]=READ(0xd0026208);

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
