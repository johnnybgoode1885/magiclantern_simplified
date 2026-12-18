/* One Canon buffer, no redirects. The 25 Hz callback also fires on
 * skipped RAW passes. Gate on physical cursor movement and idle instead. */
static unsigned jp_hash_rows(unsigned row,unsigned rows)
{
    unsigned h=2166136261u;
    for(unsigned y=row;y<row+rows;y+=8){
        unsigned p=JP_CANON+112+y*JP_PITCH;
        h=(h^READ(p))*16777619u;
        h=(h^READ(p+7164))*16777619u;
    }
    return h;
}
static int jp_terminal(void)
{
    return jp_geometry() && !READ(0xd0026400) && READ(0xd0026408)==JP_LAST;
}
static int jp_gate(unsigned *log,struct jp_frame *f)
{
    unsigned start=get_us_clock(),last=start,prev=0,latest=0,samples=0;
    while((unsigned)get_us_clock()-start<155000u){
        if(!jp_geometry())return 0;
        unsigned state=READ(0xd0026400),p=READ(0xd0026408);
        unsigned now=get_us_clock();
        if(state==8 && p>=JP_BASE && p<=JP_LAST){
            if(p<prev)samples=0;
            if(p!=prev)samples++;
            prev=p;latest=now;
        }else if(!state && p==JP_LAST && samples>=2){
            if(prev<JP_BASE+1900u*JP_PITCH || now-latest>3500u)return 0;
            f->tick=latest;
            f->id=raw_5d4_write_completions();
            f->hash=jp_hash_rows(0,1440);
            f->copied=jp_hash_rows(1440,720);
            log[0]=now-latest;
            unsigned edge=ram(0xdc4c08);
            last=get_us_clock();
            while((unsigned)get_us_clock()-latest<17000u){
                unsigned cur=ram(0xdc4c08),at=get_us_clock();
                if(!jp_terminal())return 0;
                if(cur!=edge){
                    log[1]=at-last;
                    log[2]=at-latest;
                    if(at-last>=8400u || at-latest<6000u || at-latest>16500u)return 0;
                    while((unsigned)get_us_clock()-last<3600u){}
                    if(ram(0xdc4c08)!=cur || !jp_terminal() ||
                       (unsigned)get_us_clock()-last>=8500u)return 0;
                    f->observed_us=get_us_clock();
                    return f->observed_us-latest<17000u;
                }
                last=at;
            }
            return 0;
        }
    }
    return 0;
}
static int jp_confirm(struct jp_frame *f)
{
    if(!jp_terminal() || jp_hash_rows(0,1440)!=f->hash ||
       jp_hash_rows(1440,720)!=f->copied || !jp_terminal())return 0;
    f->copy_us=(unsigned)get_us_clock()-f->tick;
    return f->copy_us<46500u;
}
