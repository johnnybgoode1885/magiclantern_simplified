/* Connection IDs are candidates. No additional engine or DMA writes. */
static const unsigned extra[]={0x30001,0x50002,0x10009,0x20010};
static unsigned check_extra(unsigned p,int held){
    unsigned t=ram(0x1ac14c4),mask=0,ok=1;
    if(!valid(t)||ram(0x1ac14bc)!=0x1d90684||ram(0x1ac14c0)!=0x1d9068c)return 0;
    for(unsigned i=0;i<4;i++){
        unsigned state=resource(t+8*(extra[i]>>16),extra[i]);
        mask|=state<<(2*i);
        if(held?state!=1:(state!=0&&state!=2))ok=0;
    }
    words[p][0]=mask;
    words[p][1]=ram(0xda3b18);
    words[p][2]=ram(0xd74040);
    return ok;
}
