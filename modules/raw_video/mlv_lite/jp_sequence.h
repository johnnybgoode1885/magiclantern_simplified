/* Producer qualification before the overlapping pair. Re-arm the same
 * one-shot hook only after an observed terminal, never from a callback.
 * Three independent upper grants. Canon still owns the low destination. */
static unsigned jp_seq[6][3];
static unsigned jp_slot(unsigned i)
{
    return ((unsigned)(uintptr_t)jp_grants[i]+127)&~63u;
}
static int jp_seq_guard(unsigned base)
{
    return READ(base-4)==0x541fea10 && READ(base+JP_FULL)==0x541fea11;
}
static int jp_sequence(void)
{
    unsigned t0=get_us_clock(),i=0,last=0,seen=0;
    int status=JP_OK;
    unsigned target=jp_slot(0);
    if(!jp_arm(target))return JP_MODE;
    while(i<6 && (unsigned)get_us_clock()-t0<440000u){
        if(!jp_movie() || !raw_lv_is_enabled() || ram(0xd92410)!=0x08a41d0a ||
           ram(0xda324c)!=32 || jp_conflict){status=JP_MODE;break;}
        if(!(i&1) && !jp_claimed)continue;
        unsigned base=(i&1)?JP_BASE:target&0x3fffffffu;
        unsigned s=READ(0xd0026400),p=READ(0xd0026408);
        if(READ(0xd0026400)!=s)continue;
        if(s==8 && p>=base && p<=base+2213*JP_PITCH){
            if(p<last){status=JP_CURSOR;break;}
            if(p!=last)seen++;
            last=p;
        }else if(!s && seen>=2 && p==base+2213*JP_PITCH){
            unsigned end=get_us_clock();
            jp_seq[i][0]=end;
            jp_seq[i][1]=base;
            jp_seq[i][2]=jp_stride_hash((base|0x40000000)+JP_TOP*JP_PITCH);
            if(!(i&1)){
                if(jp_seen!=target || !jp_seq_guard(target) || !jp_detach()){
                    status=JP_RELEASE;break;
                }
                if(i<4){
                    target=jp_slot(i/2+1);
                    if(!jp_arm(target)){status=JP_CHANNEL;break;}
                }
            }
            i++;last=seen=0;
        }
    }
    int detached=jp_detach();
    /* On an incomplete sequence never return an unconfirmed grant. */
    if(!detached || (i!=6 && jp_claimed)){
        pinned=1;
        return JP_RELEASE;
    }
    if(status!=JP_OK)return status;
    if(i!=6)return JP_TIMEOUT;
    for(unsigned j=0;j<6;j++){
        if(!(j&1)){
            unsigned base=jp_slot(j/2);
            if(!jp_seq_guard(base) || jp_stride_hash(base+JP_TOP*JP_PITCH)!=jp_seq[j][2]){
                pinned=1;return JP_GUARD;
            }
        }
        for(unsigned k=0;k<j;k++)if(jp_seq[k][2]==jp_seq[j][2])return JP_REPEAT;
        if(j && (jp_seq[j][0]-jp_seq[j-1][0]<38000u ||
                 jp_seq[j][0]-jp_seq[j-1][0]>41708u))return JP_CADENCE;
    }
    return JP_OK;
}
