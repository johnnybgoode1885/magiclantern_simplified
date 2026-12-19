/* Only raw4k_task advances this producer. The one-shot Canon hook routes
 * a single pass. No task, delayed callback or unbounded allocation per frame.
 * Counters are absolute. Modulo arithmetic selects storage only. */
struct jp_roll_state {
    unsigned issued, captured, samples, cursor, checked, fault;
    unsigned since, peak, prior, active, overlap, launching;
    unsigned preview, sample, lo, hi;
    unsigned metadata[2][6],tail;
};
static struct jp_roll_state jr;
static unsigned jp_limit;
static volatile unsigned jp_goal,jp_stop;
static int parked(void){
    return jp_verified && jp_index<6 && jp_movie() && raw_lv_is_enabled() &&
        ram(0xd92410)==0x08a41d0a && ram(0xda324c)==32 && jp_safe(jp_index);
}
static void jp_roll_reset(void){
    memset(&jr,0,sizeof(jr));
    jp_goal=jp_limit=6;
    jp_stop=0;
}
static int jp_issue(void){
    unsigned slot=jr.issued%6;
    /* A JPEG job retires only after both readers and Stop completed. */
    if(jr.issued-jp_ready_count>=6)return JP_GAP;
    if(!jp_safe(slot))return JP_GUARD;
    if(!jp_arm(jp_slot(slot)))return JP_CHANNEL;
    jr.issued++;
    if(jr.issued-jp_ready_count>jr.peak)jr.peak=jr.issued-jp_ready_count;
    return JP_OK;
}
/* Retain edges across Stop, Set, route validation and trial entry.
 * Keep the lower timestamp so preemption cannot inflate the lease. */
static void jp_preview(unsigned ptr,unsigned at){
    if(jr.preview!=ptr){
        jr.lo=jr.sample;
        jr.hi=at;
        jr.preview=ptr;
    }
    jr.sample=at;
}
static void jp_pump(void){
    if(!jr.active || jr.fault)return;
    jp_preview(ram(0xdc4c08),get_us_clock());
    if(jp_stop)jp_limit=jr.issued;
    else if(jr.issued<6)jp_limit=jp_goal;
    if(jr.captured==jp_limit)return;
    unsigned i=jr.captured,j=i%6,base=jp_slot(j)&0x3fffffffu;
    unsigned s=READ(0xd0026400),p=READ(0xd0026408);
    if(READ(0xd0026400)!=s)return;
    if(jp_conflict){jr.fault=JP_RELEASE;return;}
    if(s==8 && p>=base && p<=base+2213*JP_PITCH){
        if(p<jr.cursor){jr.fault=JP_CURSOR;return;}
        if(p!=jr.cursor)jr.samples++;
        jr.cursor=p;
        if(!jr.checked && jr.samples>=2 && jp_claimed && !jp_running){
            if(jp_seen!=jp_slot(j) || !jp_detach()){jr.fault=JP_RELEASE;return;}
            jr.checked=1;
            if(jr.issued<jp_limit){
                if(!parked()){jr.fault=JP_MODE;return;}
                jr.fault=jp_issue();
            }
        }
        if(jr.launching && i>jp_ready_count)jr.overlap=jp_ready_count+1;
    }else if(!s && jr.samples>=2 && p==base+2213*JP_PITCH){
        unsigned now=get_us_clock(),gap=now-jr.since;
        if(!jr.checked){jr.fault=JP_CHANNEL;return;}
        if(!jp_safe(j)){jr.fault=JP_GUARD;return;}
        unsigned hash=jp_stride_hash(jp_input[j]);
        jp_seq[j][0]=now;jp_seq[j][1]=base;jp_seq[j][2]=hash;
        if(i && (gap<32000 || gap>48000))jr.fault=JP_CADENCE;
        if(i && jr.prior==hash)jr.fault=JP_REPEAT;
        jr.prior=hash;jr.since=now;jr.captured++;
        jr.samples=jr.cursor=jr.checked=0;
    }
    if((unsigned)get_us_clock()-jr.since>(i?60000u:180000u))jr.fault=JP_TIMEOUT;
}
static int jp_schedule_roll(void){
    unsigned start=get_us_clock();
    if(!jr.active){
        if(!jp_geometry())return 0;
        jr.since=start;
        jr.fault=jp_issue();
        if(jr.fault)return 0;
        jr.active=1;
    }
    /* The exposure is private until both cores retire. Keep the preview
     * synchronization even when the encoder is draining queued frames. */
    while((unsigned)get_us_clock()-start<210000u){
        jp_pump();
        if(jr.fault || !parked())return 0;
        unsigned cur=ram(0xdc4c08),now=get_us_clock();
        jp_preview(cur,now);
        if(jr.captured<=jp_ready_count || !jr.lo)continue;
        unsigned lo=jr.lo,hi=jr.hi;
        if(hi-lo>=(jp_ready_count?11000u:8400u) ||
           now-lo>=(jp_ready_count?10500u:7500u))continue;
        while((unsigned)get_us_clock()-lo<3600u)jp_pump();
        if(jr.fault)return 0;
        if(ram(0xdc4c08)!=cur || !jp_safe(jp_index) ||
           jp_stride_hash(jp_input[jp_index])!=jp_seq[jp_index][2])return 0;
        if((unsigned)get_us_clock()-lo>(jp_ready_count?10800u:7800u))continue;
        words[35][0]=cur;words[35][1]=hi;words[35][2]=hi-lo;
        return 1;
    }
    jr.fault=JP_TIMEOUT;
    return 0;
}
/* A failed run can leave a private destination in flight. Detach, then
 * observe an advancing stock writer and its terminal before releasing RAM.
 * Never infer idleness from a stale terminal cursor alone. */
static int jp_roll_drain(void){
    if(!jr.active)return 1;
    jr.active=0;
    if(!jp_detach())return 0;
    unsigned start=get_us_clock(),last=0,seen=0;
    while((unsigned)get_us_clock()-start<260000u){
        unsigned s=READ(0xd0026400),p=READ(0xd0026408);
        if(s!=READ(0xd0026400))continue;
        if(s==8 && p>=JP_BASE && p<=JP_LAST){
            if(p<last)seen=0;
            if(p!=last)seen++;
            last=p;
        }else if(!s && seen>=2 && p==JP_LAST && ram(0xd92408)==JP_BASE &&
                 (unsigned)get_us_clock()-start>90000u){
            for(unsigned i=0;i<6;i++)if(!jp_safe(i))return 0;
            return jp_detach() && READ(0x476d8)==0x46201988;
        }else if(s || p!=JP_LAST)seen=last=0;
    }
    return 0;
}
