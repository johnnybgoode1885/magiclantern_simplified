/* Diagnostic only. Retain two different frames with the tap off between
 * requests. Never use this path to claim continuous frame cadence. */
static int jp_moving(void)
{
    unsigned start=get_us_clock(),last=0;
    while((unsigned)get_us_clock()-start<95000u){
        if(!jp_geometry())return 0;
        unsigned p=READ(0xd0026408);
        if(READ(0xd0026400)!=8 || p<=JP_BASE || p>=JP_LAST)continue;
        if(last && p>last)return 1;
        last=p;
    }
    return 0;
}
/* The generic callback continues at 25 Hz even while EDMAC8 is parked.
 * Keep the count as telemetry only during the stopped-buffer copy. */
static int jp_still(void)
{
    return jp_idle_source() &&
           raw_5d4_write_edmac8()==JP_LAST && READ(0xd0026400)==0 &&
           READ(0xd0026408)==JP_LAST;
}
static int jp_stage(unsigned dst,int channel,struct jp_frame *out,
                    unsigned before,const struct jp_frame *prior)
{
    unsigned id=raw_5d4_write_completions();
    out->id=id;
    out->tick=raw_5d4_write_ticks();
    if(id==before || id-before>128 || (prior && prior->id==id))return JP_GAP;
    if(!jp_still())return JP_CURSOR;
    unsigned hash=jp_stride_hash(JP_CANON);
    for(unsigned i=0;i<JP_BANDS;i++){
        unsigned off=i*JP_BAND;
        if(!jp_still())return JP_CHANGED;
        unsigned t=get_us_clock();
        if(xdmac_copy_sync(channel,(void*)(uintptr_t)(dst+off),
                           (void*)(uintptr_t)(JP_CANON+off),JP_BAND))return JP_COPY;
        out->copy_us+=(unsigned)get_us_clock()-t;
        out->copied++;
    }
    out->hash=jp_stride_hash(dst);
    out->observed_us=get_us_clock();
    if(out->hash!=hash || jp_stride_hash(JP_CANON)!=hash || !jp_still())return JP_CHANGED;
    return prior && prior->hash==hash ? JP_REPEAT : JP_OK;
}
