/* One owner, one fixed RAW14 producer. The cursor at row 2213 is not
 * sufficient to prove completion. Require an active pass, a new writer
 * callback, an idle channel and stable samples from every copied band. */
enum {
    JP_BASE=0x06201988, JP_PITCH=7434, JP_TOP=28, JP_ROWS=2160,
    JP_LAST=JP_BASE+2213*JP_PITCH, JP_BYTES=JP_PITCH*JP_ROWS,
    JP_BAND=216*JP_PITCH, JP_BANDS=JP_BYTES/JP_BAND,
    JP_CANON=(JP_BASE|0x40000000)+JP_TOP*JP_PITCH
};
enum jp_fault {
    JP_OK, JP_MODE, JP_ALLOC, JP_CHANNEL, JP_TIMEOUT, JP_GAP, JP_COPY,
    JP_CURSOR, JP_CHANGED, JP_REPEAT, JP_CADENCE, JP_GUARD, JP_RELEASE
};
struct jp_frame {
    unsigned id, tick, hash, copied, copy_us, observed_us;
};
static unsigned jp_stride_hash(unsigned base)
{
    unsigned h=2166136261u;
    for(unsigned i=0;i<JP_BANDS;i++){
        unsigned p=base+i*JP_BAND;
        for(unsigned j=0;j<32;j+=4){
            h=(h^READ(p+112+j))*16777619u;
#if defined(JP_OVERLAP) || defined(JP_QUEUE)
            /* Keep all sampled words inside the encoded 7168 bytes. */
            h=(h^READ(p+JP_BAND-192+j))*16777619u;
#else
            h=(h^READ(p+JP_BAND-160+j))*16777619u;
#endif
        }
    }
    return h;
}

static inline int jp_snapshot(unsigned dst, int channel, struct jp_frame *out,
                       const struct jp_frame *prior)
{
    unsigned start=get_us_clock(), id=0, last=0, active=0, samples=0;
    while((unsigned)get_us_clock()-start<140000u){
        if(!jp_geometry())return JP_MODE;
        unsigned n=raw_5d4_write_completions();
        unsigned s=READ(0xd0026400), p=READ(0xd0026408);
        if(n!=raw_5d4_write_completions() || s!=READ(0xd0026400))continue;
        if(!active){
            if(prior && n!=prior->id)return JP_GAP;
            if(s!=8 || p<=JP_BASE || p>=JP_BASE+JP_PITCH*720)continue;
            active=1;
            id=n;
        }
        if(n!=id && n!=id+1)return JP_GAP;
        if(s==8){
            if(n!=id || p<last || p<JP_BASE || p>JP_LAST)return JP_CURSOR;
            if(p!=last)samples++;
            last=p;
        }else if(s!=0 || p!=JP_LAST){
            return JP_CURSOR;
        }
        /* The last 26 rows are outside the DCI crop. Never touch the
         * current writer row. A delayed copy may consume the idle tail. */
        if(out->copied<JP_BANDS &&
           p>=JP_BASE+(JP_TOP+2)*JP_PITCH+(out->copied+1)*JP_BAND){
            unsigned off=out->copied*JP_BAND;
            unsigned t=get_us_clock();
            if(xdmac_copy_sync(channel,(void*)(uintptr_t)(dst+off),
                               (void*)(uintptr_t)(JP_CANON+off),JP_BAND))
                return JP_COPY;
            out->copy_us+=(unsigned)get_us_clock()-t;
            out->copied++;
            continue;
        }
        if(s || n==id)continue;
        if(samples<2 || out->copied!=JP_BANDS || raw_5d4_write_edmac8()!=JP_LAST)
            return JP_CURSOR;
        unsigned tick=raw_5d4_write_ticks();
        unsigned hash=jp_stride_hash(dst);
        if(hash!=jp_stride_hash(JP_CANON) || !jp_geometry() ||
           READ(0xd0026400) || READ(0xd0026408)!=JP_LAST ||
           raw_5d4_write_completions()!=n || raw_5d4_write_ticks()!=tick)
            return JP_CHANGED;
        out->id=n;out->tick=tick;out->hash=hash;out->observed_us=get_us_clock();
        if(prior){
            if(n!=prior->id+1)return JP_GAP;
            if(hash==prior->hash)return JP_REPEAT;
            unsigned period=(tick-prior->tick)&0xfffffu;
            if(period<38000 || period>41708)return JP_CADENCE;
        }
        return JP_OK;
    }
    return JP_TIMEOUT;
}
