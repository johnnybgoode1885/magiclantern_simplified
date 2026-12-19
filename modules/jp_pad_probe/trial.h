static void reader(unsigned p){
    words[p][0]=READ(R0_DMA);words[p][1]=READ(R0_DMA+8);words[p][2]=READ(R0_DMA+0x30);
}
static void core(unsigned p){
    words[p][0]=READ(CORE0);words[p][1]=READ(CORE0+0x44);words[p][2]=READ(CORE0+0x20);
}
static unsigned first_start;
static int trial(unsigned D,unsigned B){
#ifdef JP_ROLL
    unsigned retry=0;
preflight:
    /* A scheduler interruption can expire a valid preview observation
     * before IRQ install. Repeat all checks once, never a DMA launch. */
    ;
#endif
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
#ifdef JP_ROLL
    if(!jp_schedule_roll())return 0;
    unsigned prev=words[35][0],now=words[35][1],last=now;
    int paired=0;
#elif defined(JP_OVERLAP)
    if(!jp_schedule())return 0;
    unsigned prev=words[35][0],now=words[35][1],last=now;
    int paired=0;
#elif defined(JP_LIVE)
    struct jp_frame *frame=&jp_frames[jp_index];
    if(!jp_gate(words[95+jp_index],frame))return 0;
    unsigned prev=ram(0xdc4c08),now=frame->observed_us,last=now;
    int paired=0;
    words[35][0]=prev;words[35][1]=now;
#else
    unsigned prev=ram(0xdc4c08),edge=get_us_clock(),last=edge,now=edge;
    if(previous[1]){
        words[88][2]=edge;
        if(words[88][0]!=prev&&edge-words[88][1]<3500){
            words[87][0]=prev;words[87][1]=words[88][1];words[87][2]=edge;
        }
    }
    /* A preview change observed during setup is valid only inside the same timing guard. */
    /* An observed change across a scheduler gap is usable only on the
     * next 4K25 phase. Bound both uncertainty and time since detection. */
    unsigned phase=edge-first_start;
    int paired=previous[1]&&words[87][0]==prev&&phase>=38000&&phase<=41300&&
        edge-words[87][1]<8400&&edge-words[87][2]<3000;
    if(paired){
        last=words[87][1];now=words[87][2];
    }else if(previous[1]&&words[87][0]==prev&&edge-words[87][1]<3750){
        last=words[87][1];now=words[87][2];
    }else
    do {
        unsigned cur=ram(0xdc4c08);
        now=get_us_clock();
        if(now-edge>=120000)return 0;
        if(prev!=cur)words[35][2]=now-last;
        if(prev!=cur&&now-last<4300){prev=cur;break;}
        prev=cur;last=now;
    }while(1);
    if(!paired){
        while((unsigned)get_us_clock()-last<3600u){}
        if(ram(0xdc4c08)!=prev)return 0;
    }
    if(!parked()||((unsigned)get_us_clock()-last)>(paired?8500u:4400u))return 0;
    words[35][0]=prev;words[35][1]=now;words[35][2]=now-last;
#endif
    if(ram(0xd92208)!=(output_addr&0x3fffffff)||ram(0xd71208)!=82||
       ram(0xd710f0)!=0x203||ram(0x1aca374)!=0x1c34571||ram(0x1ac2de4)!=44||count)return 0;
    if(previous[1]){
        words[86][0]=locked();words[86][1]=ours();words[86][2]=READ(0xd0026208);
        if(!words[86][1]||words[86][0]!=0x1ff||words[86][2]!=(output_addr&0x3fffffff))return 0;
    }
    if(paired&&(ram(0xdc4c08)!=prev||(unsigned)get_us_clock()-first_start>41500||
       (unsigned)get_us_clock()-last>=8500))return 0;
    words[86][1]|=paired<<1;
#ifdef JP_ROLL
    if(jr.fault || !parked())return 0;
    if(ram(0xdc4c08)!=prev ||
       (jr.assisted && !jp_next_pass(get_us_clock())) ||
       (unsigned)get_us_clock()-now+words[35][2]>jp_preview_limit()){
        if(!retry++)goto preflight;
        return 0;
    }
#elif defined(JP_OVERLAP)
    if(!jp_guard_time(jp_index)||ram(0xdc4c08)!=prev)return 0;
#elif defined(JP_LIVE)
    if(!jp_terminal()||ram(0xdc4c08)!=prev||
       (unsigned)get_us_clock()-frame->tick>17500u)return 0;
#endif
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
    first_start=t;
    words[34][2]=t-now;
    ((void(*)(unsigned))0xfe158541)(0);
    core(43);
    unsigned start=t;
    words[16][0]=ram(0xd6d004);words[16][1]=ram(0xd6d034);words[16][2]=ram(0xda3224);
    if(!events0[0]&&!events0[1]){
        launched=words[31][0]=1;
        dma_write(R0_DMA+0xd4,1);
        dma_write(R0_DMA,1);
        ((void(*)(void))0xfe55e641)();
        words[34][0]=get_us_clock()-start;
    }
    while(!events0[0]&&!events0[1]&&(unsigned)get_us_clock()-t<65000){
#ifdef JP_ROLL
        jr.launching=1;jp_pump();
#elif defined(JP_OVERLAP)
        if(!jp_index)jp_watch(1);
#endif
    }
#ifdef JP_ROLL
    jr.launching=0;
#endif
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
    while(words[31][0]&&!count&&(unsigned)get_us_clock()-start<34000u){}
    for(unsigned j=0;j<20&&words[31][0]&&!count;j++)msleep(10);
    words[31][1]=count;words[31][2]=count?stamp-start:0;
    unsigned addr=rec&0x3fffffff;
#ifdef JP_ROLL
    jp_pump();
    int intact=count==1 && !jr.fault && jp_safe(jp_index) &&
        jp_stride_hash(jp_input[jp_index])==jp_seq[jp_index][2];
#elif defined(JP_OVERLAP)
    int intact=count==1 && jp_intact();
#elif defined(JP_LIVE)
    int intact=count==1 && jp_confirm(frame);
#endif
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
#if defined(JP_LIVE) || defined(JP_OVERLAP) || defined(JP_ROLL)
    if(!intact)return 0;
#endif
    return events0[1]==1&&!events0[0]&&((values0[1]+1)&~1u)==words[51][1]-(D&0x3fffffff)&&words[51][2]==4&&(READ(D)&65535)==0xd8ff;
}
