/* Core 0 only. Never install over an existing vector. */
static volatile unsigned stamp0;
static volatile unsigned events0[2],values0[2];
static void notify0(unsigned lane,unsigned value){
    stamp0=get_us_clock();
    values0[lane&1]=value;
    events0[lane&1]++;
}
static int defaults0(void){
    return !READ(0x20420)&&!READ(0x20424)&&!READ(0x10578)&&!READ(0x10584)&&
           READ(0x105c0)==0xfe157741&&READ(0x105cc)==0xfe157747;
}
static unsigned install0(void){
    return ((unsigned(*)(unsigned,void(*)(unsigned,unsigned),unsigned,void(*)(unsigned,unsigned),unsigned))0xfe158717)
        (0,notify0,0,notify0,1);
}
static int installed0(void){
    return READ(0x20420)==0xfe157729&&!READ(0x20424)&&!READ(0x10578)&&READ(0x10584)==1&&
        READ(0x105c0)==(unsigned)notify0&&READ(0x105cc)==(unsigned)notify0;
}
static unsigned remove0(void){
    return ((unsigned(*)(unsigned))0xfe15877f)(0);
}
