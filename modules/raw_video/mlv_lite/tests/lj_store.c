/* Host: cc -O2 tests/lj_store.c && ./a.out. The embedded test uses
 * the same functions with a separate entry point. */
#include "../fhd_lj_store.h"
#define REQUIRE(x) do { if (!(x)) return __LINE__; } while (0)
#ifndef LJ_QMAX
#define LJ_QMAX 512
#endif
static struct lj_record queue[LJ_QMAX];
static unsigned visits, decisions, wraps, runs, peak;

static int store_test(const uint32_t *sizes, unsigned length, unsigned batch)
{
    const uint32_t grant = 0x3458000, high = 0x50000000;
    const uint32_t starts[] = {high+0x12000+7*0x500000, 0x43000000, 0x43000000+grant, 0x59000000};
    const uint32_t ends[] = {high+grant-0xc0000, 0x43000000+grant, 0x43000000+2*grant, 0x59000000+grant};
    struct lj_place p = {0, starts[0], 0};
    uint32_t head = UINT32_MAX-79, tail = head;
    for (unsigned j = 0; j < length;)
    {
        uint32_t n = sizes ? sizes[j] : (j%3 ? (j*129971u)%0x4fffff+1 : 256);
        REQUIRE(n && n <= 0x500000);
        uint32_t depth = head-tail;
        if (depth > peak) peak = depth;
        uint32_t oldest = depth ? queue[tail%LJ_QMAX].hdr : 0;
        struct lj_place before = p;
        int ok = depth < LJ_QMAX && lj_room(&p, starts, ends, 4, oldest, 32, 4096, 0x500000);
        /* Independent reference: reproduce the former per-record scan. */
        unsigned area = before.area, pos = before.pos;
        uint32_t out = (pos+4127)&~4095u;
        if (out+0x500000 > ends[area])
        {
            area = (area+1)%4;
            pos = starts[area];
            out = pos+4096;
        }
        int safe = depth < LJ_QMAX;
        for (uint32_t i = tail; safe && i != head; i++)
        {
            visits++;
            const struct lj_record *r = &queue[i%LJ_QMAX];
            if (pos < r->end && r->hdr < out+0x500000) safe = 0;
        }
        decisions++;
        REQUIRE(ok == safe);
        if (ok)
        {
            REQUIRE(p.area == area && p.pos == pos && p.dma == out);
            if (area < before.area) wraps++;
            uint32_t end = (out+n+3)&~3u;
            queue[head++%LJ_QMAX] = (struct lj_record){pos,out,n,end,j++,0};
            p.pos = end;
        }
        else
        {
            REQUIRE(before.pos == p.pos && before.area == p.area && depth);
            unsigned drain = batch < depth ? batch : depth;
            while (drain)
            {
                const struct lj_record *first = &queue[tail%LJ_QMAX];
                unsigned g = 0;
                while (g < 4 && (first->hdr < starts[g] || first->hdr >= ends[g])) g++;
                REQUIRE(g < 4);
                unsigned count = drain > 6 ? 6 : drain;
                uint32_t bytes;
                unsigned k = lj_span(queue,LJ_QMAX-1,tail,count,ends[g],16u<<20,&bytes);
                REQUIRE(k && k <= count && bytes <= (16u<<20));
                REQUIRE(first->hdr+bytes == queue[(tail+k-1)%LJ_QMAX].end && first->hdr+bytes <= ends[g]);
                tail += k;
                drain -= k;
                runs++;
            }
        }
    }
    return 0;
}

static int boundaries(void)
{
    uint32_t lo[] = {0x41000000,0x42000000}, hi[] = {0x42000000,0x43000000};
    struct lj_place p = {0,lo[0]+4068,0};
    REQUIRE(!lj_separate(lo[0],0x01000000,4096));
    REQUIRE(!lj_separate(lo[0],lo[0]+4092,4096));
    REQUIRE(lj_separate(lo[0],lo[0]+4096,4096));
    REQUIRE(!lj_room(&p,lo,hi,2,p.pos+4096+0x500000,32,4096,0x500000));
    REQUIRE(lj_room(&p,lo,hi,2,p.pos+4124+0x500000,32,4096,0x500000));
    REQUIRE(!lj_room(&p,lo,hi,2,p.pos,32,4096,0x500000));
    REQUIRE(!lj_room(&p,lo,hi,2,0x60000000,32,4096,0x500000));
    p.pos=hi[0]-64;
    REQUIRE(!lj_room(&p,lo,hi,2,p.pos+32,32,4096,0x500000));
    REQUIRE(lj_room(&p,lo,hi,2,0,32,4096,0x500000) && p.pos==lo[1]);
    p.pos=hi[1];
    REQUIRE(!lj_room(&p,lo,hi,2,lo[0],32,4096,0x500000));
    REQUIRE(lj_room(&p,lo,hi,2,0,32,4096,0x500000) && p.pos==lo[0]);
    queue[LJ_QMAX-1]=(struct lj_record){.hdr=hi[0]-512,.end=hi[0]};
    queue[0]=(struct lj_record){.hdr=hi[0],.end=hi[0]+512};
    uint32_t bytes;
    REQUIRE(lj_span(queue,LJ_QMAX-1,UINT32_MAX,2,hi[0],1024,&bytes)==1 && bytes==512);
    REQUIRE(lj_span(queue,LJ_QMAX-1,UINT32_MAX,2,hi[1],1024,&bytes)==2 && bytes==1024);
    uint32_t slots[15] = {1}, starts[] = {10, 400, 200, 600}, ends[] = {20, 500, 300, 699};
    REQUIRE(lj_expand_ring(slots,6,15,30,starts,ends,4,10)==6);
    REQUIRE(starts[1]==400 && starts[2]==200 && starts[3]==600 && !slots[6]);
    ends[3]++;
    REQUIRE(lj_expand_ring(slots,6,15,30,starts,ends,4,10)==15);
    REQUIRE(slots[0]==1 && starts[0]==10);
    for (unsigned g=1; g<4; g++)
    {
        REQUIRE(starts[g]==ends[g]-10);
        for (unsigned i=0; i<3; i++)
            REQUIRE(slots[6+3*(g-1)+i]==ends[g]-100+30*i);
    }
    REQUIRE(lj_span(queue,LJ_QMAX-1,UINT32_MAX,2,hi[1],1023,&bytes)==1);
    REQUIRE(!lj_span(queue,LJ_QMAX-1,UINT32_MAX,2,hi[1],511,&bytes));
    return 0;
}
#ifndef EMBEDDED_TEST
#include <stdio.h>
int main(void)
{
    int result = boundaries();
    for (unsigned batch=1; !result && batch<=16; batch*=4)
        result=store_test(NULL,50000,batch);
    /* Small frames hit the record limit long before the byte limit.
     * Exercise full, retirement and reuse across 32-bit counter wrap. */
    static uint32_t tiny[3*LJ_QMAX];
    for (unsigned i=0;i<3*LJ_QMAX;i++) tiny[i]=128*1024;
    if (!result) result=store_test(tiny,3*LJ_QMAX,4);
    if (!result && peak!=LJ_QMAX) result=__LINE__;
    if (result) fprintf(stderr,"failed line %d\n",result);
    printf("%u decisions, %u reference visits, %u wraps, %u runs, peak %u\n",
           decisions,visits,wraps,runs,peak);
    return !!result;
}
#endif
