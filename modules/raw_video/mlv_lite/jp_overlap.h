/* One additional pass in the normally skipped bank. Retain both inputs
 * and four outputs through comparison. Time the actual writer separately. */
static unsigned jp_started;
static unsigned jp_samples[2],jp_cursor[2];
static void jp_watch(unsigned i)
{
    if(!jp_started || !jp_claimed || jp_frames[i].copied)return;
    unsigned base=i?JP_BASE:jp_high&0x3fffffffu;
    unsigned s=READ(0xd0026400),p=READ(0xd0026408);
    if(READ(0xd0026400)!=s)return;
    if(s==8 && p>=base && p<=base+2213*JP_PITCH){
        if(p<jp_cursor[i])jp_conflict=1;
        if(p!=jp_cursor[i])jp_samples[i]++;
        jp_cursor[i]=p;
    }else if(!s && jp_samples[i]>=2 && p==base+2213*JP_PITCH){
        struct jp_frame *f=&jp_frames[i];
        f->observed_us=get_us_clock();
        f->id=raw_5d4_write_completions();
        f->tick=raw_5d4_write_ticks();
        f->copied=jp_samples[i];
        words[99+i][0]=p;
        words[99+i][1]=jp_cursor[i];
        words[99+i][2]=ram(0xd92408);
    }
}
static int jp_guard_time(unsigned i){
    return !jp_conflict && jp_frames[i].copied && jp_guard_ok() &&
        (unsigned)get_us_clock()-jp_frames[i].observed_us<19200u &&
        (!i || (!READ(0xd0026400) && READ(0xd0026408)==JP_LAST));
}
static int jp_schedule(void){
    unsigned i=jp_index;
    struct jp_frame *f=&jp_frames[i];
    unsigned start=get_us_clock(),cur=ram(0xdc4c08),prev=start;
    unsigned *log=words[95+i];
    if(i && words[88][0] && cur!=words[88][0] && start-words[88][1]<11000){
        words[87][0]=cur;words[87][1]=words[88][1];words[87][2]=start;
    }
    if(!i){
        if(!jp_geometry() || !jp_arm(jp_input[0]-JP_TOP*JP_PITCH))return 0;
        jp_started=1;
    }
    while((unsigned)get_us_clock()-start<(i?22000u:155000u)){
        jp_watch(i);
        if(jp_conflict || !jp_movie())return 0;
        unsigned v=ram(0xdc4c08),now=get_us_clock();
        if(f->copied){
            if(i && !words[106][2]){words[106][0]=now-f->observed_us;words[106][1]=now-words[87][2];words[106][2]=cur;}
            if(!jp_guard_time(i) || jp_running || jp_seen!=jp_high)return 0;
            if(!f->hash)f->hash=jp_stride_hash(jp_input[i]);
            /* Set can finish on the preview edge. Reuse its bounded
             * observation only when it belongs to this exact pass. */
            int caught=i && words[87][0]==v && words[87][1] &&
                words[87][1]-f->observed_us<17000u &&
                now-words[87][1]<11500u && now-words[87][2]<5500u;
            if(caught){prev=words[87][1];now=words[87][2];}
            if(caught || v!=cur){
                log[0]=now-f->observed_us;log[1]=now-prev;log[2]=v;
                if(now-prev>=(i?11000u:8400u) || log[0]<5500u || log[0]>(i?18750u:17000u))return 0;
                if(!i || now-prev<1000u)while((unsigned)get_us_clock()-prev<3600u){}
                if(ram(0xdc4c08)!=v || (unsigned)get_us_clock()-prev>(i?11500u:8500u))return 0;
                if(i){
                    unsigned dt=f->observed_us-jp_frames[0].observed_us;
                    if(dt<38000 || dt>41708)return 0;
                }
                words[35][0]=v;words[35][1]=now;words[35][2]=now-prev;
                return jp_guard_time(i);
            }
        }
        prev=now;cur=v;
    }
    return 0;
}
static int jp_intact(void){
    unsigned i=jp_index;
    struct jp_frame *f=&jp_frames[i];
    if(!i)jp_watch(1);
    /* High is a one-shot lease. Its full hash is checked after drain.
     * Avoid delaying the stock Stop/Set transition. */
    if(!jp_guard_ok() || (i && (READ(0xd0026400) || jp_stride_hash(jp_input[i])!=f->hash || READ(0xd0026400))))return 0;
    if(!i)jp_watch(1);
    f->copy_us=(unsigned)get_us_clock()-f->observed_us;
    return !jp_conflict && f->copy_us<46500;
}
static int jp_drain(void){
    if(!jp_started)return 1;
    int ok=jp_detach();
    unsigned t=get_us_clock();
    while(jp_claimed && !jp_frames[1].copied && (unsigned)get_us_clock()-t<190000u){
        jp_watch(0);
        if(jp_frames[0].copied)jp_watch(1);
    }
    words[98][0]=jp_claimed;words[98][1]=jp_seen;
    words[98][2]=!!jp_frames[0].copied+!!jp_frames[1].copied;
    return ok && (!jp_claimed || (jp_seen==jp_high && jp_guard_ok() &&
        jp_frames[0].copied && jp_frames[1].copied && !jp_conflict));
}
