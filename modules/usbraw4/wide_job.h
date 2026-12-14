/* Offline M2 workspace and job parameters. Not an API to start hardware.
 * First two acquired grants hold the input pool. In each, place a private
 * 4K parameter page and 320 KiB thumbnail beyond both guarded input slots.
 * Remaining grants provide one 48 MiB output each. Keep the whole workspace
 * leased until input, thumb, output DMA and all USB consumers have stopped.
 * Capacity is a cap, not a guarantee the codec will fit every input. */
#ifndef USBRAW4_WIDE_JOB_H
#define USBRAW4_WIDE_JOB_H
#include "wide_ring.h"
enum { M2_THUMB=0x50000, M2_OUTPUT=48*1024*1024 };
struct m2_workspace {
    struct m2_ring ring;
    uint32_t param[2], thumb[2], output[2], outputs;
};
struct m2_job {
    uint32_t width, height, input, row_bytes, skip, thumb_bytes, param, thumb, output;
};

static inline int m2_plan(struct m2_workspace *m,const struct m2_lease *leases,unsigned n,uint32_t epoch)
{
    /* Validate the entire grant set together, including physical aliases. */
    struct m2_ring checked;
    if(!m || n<3 || n>4 || !m2_init(&checked,leases,n,epoch)) return 0;
    struct m2_workspace plan={0};
    if(!m2_init(&plan.ring,leases,2,epoch) ||
       !((leases[0].addr^leases[1].addr)&0x20000000u)) return 0;
    plan.outputs=n-2;
    for(unsigned i=0;i<plan.outputs;i++) {
        uint32_t start=checked.slots[2*i].base;
        plan.param[i]=start+2*M2_STRIDE;
        plan.thumb[i]=plan.param[i]+4096;
        plan.output[i]=checked.slots[4+2*i].base+4096;
        if(plan.thumb[i]+M2_THUMB+4096>(leases[i].addr&0x3fffffff)+M2_GRANT ||
           plan.output[i]+M2_OUTPUT+4096>(leases[i+2].addr&0x3fffffff)+M2_GRANT) return 0;
    }
    *m=plan;
    return 1;
}

/* part 0 is the full crop; 1 and 2 are independent left and right jobs.
 * Require the caller to hold the input and exclusively reserve output k. */
static inline int m2_describe(const struct m2_workspace *m,struct m2_ticket t,
                              unsigned k,unsigned part,struct m2_job *job)
{
    struct m2_tile tiles[2];
    if(!m || !job || k>=m->outputs || part>2 || m->ring.blocked ||
       !m2_matches(&m->ring,t,M2_READING) ||
       !m2_layout(t.base,M2_BYTES,M2_PITCH,M2_ROWS,tiles)) return 0;
    unsigned w=part ? tiles[part-1].width : M2_WIDTH;
    unsigned start=tiles[part==2].offset;
    unsigned line=w*14/8;
    /* Confirmed only for these three layouts via Omar replay. */
    unsigned thumb=(w*3/8)*(M2_HEIGHT/16);
    if(thumb>M2_THUMB || start+(M2_HEIGHT-1)*M2_PITCH+line>M2_BYTES) return 0;
    *job=(struct m2_job){w,M2_HEIGHT,t.base+start,line,M2_PITCH-line,thumb,
                         m->param[k],m->thumb[k],m->output[k]};
    return 1;
}
#endif
