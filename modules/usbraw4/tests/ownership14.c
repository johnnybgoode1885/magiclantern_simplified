/* C policy replay only, no camera calls. */
#include <stdio.h>
#include <assert.h>
#include "wide_job.h"
static struct m2_ring ring;
static unsigned epoch;
static unsigned opposite(unsigned base) {
    return base&0x20000000 ? 0x43b50000 : 0x761a8000;
}
static unsigned next_pepper(void) {
    return opposite(ring.slots[ring.issued%ring.n].base);
}
static struct m2_lease grants[4];
static const struct m2_path path={0x10,0x0010310d,0x20,5680,M2_ROWS,M2_ROWS,2,
                                  ((M2_ROWS-1u)<<16)|M2_PITCH};
static struct m2_ticket start(void) {
    struct m2_ticket t;
    assert(m2_arm(&ring,&path,next_pepper(),&t));
    assert(m2_progress(&ring,t,&path,t.base+M2_PITCH));
    return t;
}
static int publish(uint32_t ts,uint32_t hash) {
    struct m2_ticket t=start();
    assert(!m2_arm(&ring,&path,next_pepper(),&t));
    assert(m2_progress(&ring,t,&path,t.base+M2_BYTES));
    return m2_complete(&ring,t,&path,ts,hash,1,1,1);
}

int main(void) {
    unsigned n;
    assert(scanf("%u",&n)==1 && n>0 && n<=4);
    for(unsigned i=0;i<n;i++)
        assert(scanf("%x %x",&grants[i].addr,&grants[i].size)==2);
    struct m2_workspace m;
    struct m2_job job;
    assert(!m2_plan(&m,grants,2,++epoch));
    if(n>=3) {
        assert(m2_plan(&m,grants,n,++epoch));
        struct m2_ticket src;
        assert(m2_arm(&m.ring,&path,opposite(grants[0].addr),&src));
        assert(!m2_describe(&m,src,0,0,&job));
        assert(m2_progress(&m.ring,src,&path,src.base+1000));
        assert(m2_progress(&m.ring,src,&path,src.base+M2_BYTES));
        assert(m2_complete(&m.ring,src,&path,0,0,1,1,1));
        assert(m2_take(&m.ring,&src));
        assert(!m2_describe(&m,src,m.outputs,0,&job));
        assert(!m2_describe(&m,src,0,3,&job));
        for(unsigned k=0;k<m.outputs;k++)for(unsigned part=0;part<3;part++){
            assert(m2_describe(&m,src,k,part,&job));
            assert(job.param>=m.ring.slots[k*2+1].base+M2_STRIDE);
            assert(job.thumb>=job.param+4096 && job.thumb_bytes<=M2_THUMB);
            printf("job %u %u %u %u %u %u %u %u %u %u %u\n",part,k,job.width,job.height,
                   job.input,job.row_bytes,job.skip,job.thumb_bytes,job.param,job.thumb,job.output);
        }
        assert(m2_finish_read(&m.ring,src,1));
        assert(!m2_describe(&m,src,0,0,&job));
    }
    assert(m2_init(&ring,grants,n,++epoch));
    struct m2_lease bad[2]={grants[0],grants[0]};
    bad[1].addr^=0x40000000u;
    assert(!m2_init(&ring,bad,2,++epoch));
    bad[1].addr=0x1ff00000;
    assert(!m2_init(&ring,bad,2,++epoch));
    bad[0].size--;
    assert(!m2_init(&ring,bad,1,++epoch));
    struct m2_ticket t,u;
    assert(m2_packed_rows(4248,2214,2)==2213);
    assert(m2_packed_rows(5680,2214,2)==2214);
    assert(m2_packed_rows(5680,2670,2)==2670);
    struct m2_path badpath=path;
    badpath.route_shadow=0x0008310d; assert(!m2_arm(&ring,&badpath,next_pepper(),&t));
    badpath=path; badpath.pack_shadow=0x120; assert(!m2_arm(&ring,&badpath,next_pepper(),&t));
    badpath=path; badpath.height=2214; assert(!m2_arm(&ring,&badpath,next_pepper(),&t));
    badpath=path; badpath.geometry=0x08a41d0a; assert(!m2_arm(&ring,&badpath,next_pepper(),&t));
    badpath=path; badpath.geometry=0x03751270; assert(!m2_arm(&ring,&badpath,next_pepper(),&t));
    badpath=path; badpath.dma_rows--; assert(!m2_arm(&ring,&badpath,next_pepper(),&t));
    assert(!m2_take(&ring,&t));
    for(unsigned i=0;i<ring.n;i++){
        unsigned a=ring.slots[i].base;
        struct m2_tile tiles[2];
        assert(m2_layout(a,M2_BYTES,M2_PITCH,M2_ROWS,tiles));
        assert(a>= (grants[i/2].addr&0x3fffffff));
        assert(a+M2_STRIDE<=(grants[i/2].addr&0x3fffffff)+M2_GRANT);
        assert(publish(0xfffff000u+i*40000,i+1));
    }
    assert(!m2_arm(&ring,&path,next_pepper(),&t) && ring.dropped==1);
    assert(m2_hold_mask(&ring)==(1u<<n)-1 && !ring.gaps);
    assert(m2_take(&ring,&t));
    assert(!m2_arm(&ring,&path,next_pepper(),&u)); /* USB or encoder still owns first slot */
    assert(m2_finish_read(&ring,t,1));
    assert(!m2_finish_read(&ring,t,1));
    u=start();
    assert(u.base==t.base && !m2_progress(&ring,t,&path,t.base+M2_BYTES));
    assert(!m2_complete(&ring,u,&path,10,8,1,1,1)); /* short write */
    assert(!m2_arm(&ring,&path,next_pepper(),&t));
    unsigned k=1;
    while(m2_take(&ring,&t)){
        assert(t.token==++k);
        assert(m2_finish_read(&ring,t,1));
    }
    assert(k==2*n && m2_hold_mask(&ring)==1);
    /* Independent sessions below. A pinned real lease must never be reset. */
    assert(m2_init(&ring,grants,n,++epoch));
    assert(publish(0,11) && publish(40000,22));
    assert(m2_take(&ring,&t) && m2_finish_read(&ring,t,1));
    assert(m2_take(&ring,&t) && m2_finish_read(&ring,t,1));
    assert(!publish(80000,11) && !publish(120000,22));
    assert(publish(160000,33) && ring.repeats==2 && ring.gaps==1);
    assert(m2_take(&ring,&t) && !m2_finish_read(&ring,t,0) && m2_hold_mask(&ring));
    for(int i=0;i<5;i++){
        assert(m2_init(&ring,grants,n,++epoch));
        t=start();
        if(i==0)assert(!m2_progress(&ring,t,&path,t.base+M2_BYTES+4));
        else if(i==1)assert(!m2_progress(&ring,t,&path,t.base+1));
        else{
            assert(m2_progress(&ring,t,&path,t.base+M2_BYTES));
            assert(!m2_complete(&ring,t,&path,0,0,i!=2,i!=3,i!=4));
        }
        assert(m2_hold_mask(&ring)==1 && !m2_take(&ring,&t));
    }
    for(int phase=0;phase<2;phase++) {
        assert(m2_init(&ring,grants,n,++epoch));
        t=start();
        badpath=path;
        badpath.route_shadow=0x00083100; /* replayed per-frame fallback */
        if(phase) {
            assert(m2_progress(&ring,t,&path,t.base+M2_BYTES));
            assert(!m2_complete(&ring,t,&badpath,1000,1,1,1,1));
        } else assert(!m2_progress(&ring,t,&badpath,t.base+2*M2_PITCH));
        assert(ring.blocked && m2_hold_mask(&ring)==1 && !m2_take(&ring,&t));
    }
    /* Optimistic uniform job time. No setup, scheduling delay or USB costs. */
    assert(!m2_init(&ring,grants,2,0));
    assert(m2_init(&ring,grants,2,++epoch));
    unsigned p=opposite(grants[0].addr);
    assert(!m2_arm(&ring,&path,0,&t) && !m2_arm(&ring,&path,p+4,&t));
    assert(m2_arm(&ring,&path,p,&t));
    assert(m2_progress(&ring,t,&path,t.base+100));
    assert(m2_progress(&ring,t,&path,t.base+M2_BYTES));
    assert(m2_complete(&ring,t,&path,0,1,1,1,1));
    assert(m2_take(&ring,&t) && m2_finish_read(&ring,t,1));
    assert(m2_init(&ring,grants,2,++epoch));
    for(unsigned j=0;j<2;j++) {
        assert(m2_arm(&ring,&path,p,&u));
        assert((u.base^p)&0x20000000);
        if(!j) {
            assert(t.token==u.token && t.base==u.base);
            assert(!m2_progress(&ring,t,&path,t.base+100));
        }
        assert(m2_progress(&ring,u,&path,u.base+100));
        assert(m2_progress(&ring,u,&path,u.base+M2_BYTES));
        assert(m2_complete(&ring,u,&path,j*40000,j,1,1,1));
        assert(m2_take(&ring,&u) && !m2_finish_read(&ring,t,1));
    }
    assert(!m2_arm(&ring,&path,p,&u) && ring.dropped==1);
    assert(m2_arm(&ring,&path,opposite(grants[1].addr),&u));
    unsigned us;
    while(scanf("%u",&us)==1 && us) {
        assert(m2_init(&ring,grants,n,++epoch));
        unsigned due=0,now=0,reading=0;
        for(unsigned i=0;i<250;i++) {
            /* Reserve at the first sensor pair. Only deliver after 1335
             * pair intervals, with the encoder draining during capture. */
            for(unsigned event=0;event<2;event++) {
                now=i*40000+(event ? 38555:0);
                while(reading && due<=now) {
                    assert(m2_finish_read(&ring,t,1));
                    reading=m2_take(&ring,&t);
                    if(reading) due+=us;
                }
                if(!event) {
                    if(m2_arm(&ring,&path,opposite((i%2)<<29),&u))
                        assert(m2_progress(&ring,u,&path,u.base+M2_PITCH));
                } else if(ring.active) {
                    assert(m2_progress(&ring,u,&path,u.base+M2_BYTES));
                    assert(m2_complete(&ring,u,&path,now,i,1,1,1));
                    if(!reading && m2_take(&ring,&t)){reading=1;due=now+us;}
                }
            }
        }
        printf("%u us service, %u/250 admissions missed (optimistic)\n",us,ring.dropped);
        assert((us<=40000)==(ring.dropped==0));
    }
    /* Input is a normalized stock cursor trace grouped by write count.
     * Exercise the same monotonic-address check without arming hardware. */
    unsigned count,base,bytes,cursor,previous=0,off=0,groups=0,points=0;
    while(scanf("%u %x %u %x",&count,&base,&bytes,&cursor)==4){
        if(count!=previous){previous=count;off=0;groups++;}
        assert(m2_advance(&off,base,bytes,cursor)>=0);
        assert(off<bytes);
        points++;
    }
    assert(groups==5 && points==307);
    printf("%u granted blocks, %u modeled slots. %u stock active samples in %u windows. Ownership tests passed.\n",
           n,2*n,points,groups);
}
