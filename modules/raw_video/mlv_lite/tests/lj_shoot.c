#include <stdint.h>
#include <string.h>
#include <assert.h>
#include "../../../../src/exmem.h"

#define LJ_ALIGN 4096u
#define LJ_OUTMAX (5u << 20)
#define M (1u << 20)
static struct memChunk chunks[3];

static int lj_shoot_link(const void *p)
{
    return p == &chunks[0].prev || p == &chunks[1].prev || p == &chunks[2].prev;
}

static int lj_shoot_signature(const char *s, const char *expected)
{
    return s && !strcmp(s, expected);
}

static int srm_valid_ram(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffff;
    return (a & 0x80000003) == 0 && p >= 0x10000 && p <= 0x40000000 - size;
}

#include "../lj_shoot.h"

int main(void)
{
    assert(!lj_shoot_request(400*M, 0) && !lj_shoot_request(400*M, 6));
    assert(!lj_shoot_request(UINT32_MAX, 1) && !lj_shoot_request(96*M-1, 1));
    assert(lj_shoot_request(96*M, 1) == 32*M);
    assert(lj_shoot_request(400*M, 1) == 64*M);
    assert(lj_shoot_request(400*M, 2) == 128*M);
    assert(lj_shoot_request(400*M, 3) == 256*M);
    assert(lj_shoot_request(448*M, 4) == 384*M);
    assert(lj_shoot_request(448*M-1, 4) == 352*M);
    assert(lj_shoot_reserve(4, 384*M) == 64*M);
    assert(lj_shoot_reserve(4, 320*M) == 64*M);
    /* Max takes a single whole-MiB lease. Use the ordinary fallback
     * until the default setting would fit with its reserve. */
    assert(!lj_shoot_request(20*M, 5));
    assert(lj_shoot_request(320*M-1, 5) == 224*M);
    assert(lj_shoot_request(320*M, 5) == 315*M);
    assert(lj_shoot_request(420*M + M/2, 5) == 416*M);
    assert(lj_shoot_request(1024u*M, 5) == 512*M);
    assert(!lj_shoot_request(1024u*M + 1, 5));
    assert(lj_shoot_reserve(3, 256*M) == 64*M);
    assert(lj_shoot_reserve(5, 315*M) == 4*M);
    for (unsigned mb=0; mb<=1024; mb++)
        for (int mode=1; mode<=LJ_SHOOT_MAX_MODE; mode++)
        {
            uint32_t want=lj_shoot_request(mb*M,mode);
            assert(!want || (want<=512*M && want+lj_shoot_reserve(mode, want)<=mb*M));
            assert(!(want % M));
        }
    struct memSuite suite = {.signature="MemSuite", .size=64*M, .num_chunks=3,
        .first_chunk=&chunks[0].prev, .last_chunk=&chunks[2].prev};
    for (unsigned i=0; i<3; i++)
        chunks[i] = (struct memChunk){.signature="MemChunk",
            .prev=i ? &chunks[i-1].prev : &suite.last_chunk,
            .next=i==2 ? &suite.last_chunk : &chunks[i+1].prev,
            .memory_address=(void *)(uintptr_t)(0x60000070u-i*40*M),
            .size=(i==1 ? 4 : 30)*M};
    uint32_t slot[][2]={{16*M,32*M}};
    uint32_t a[LJ_SHOOT_CHUNKS], b[LJ_SHOOT_CHUNKS];
#define layout() lj_shoot_layout(&suite,64*M,slot,1,a,b)
    assert(layout()==2 && a[0]==0x60001000 && b[0]-a[0]==30*M-4096);
    assert(a[1]==a[0]-80*M && b[1]==b[0]-80*M);
    chunks[1].memory_address=(void *)0x41000000; /* short, aliases capture */
    assert(!layout());
    chunks[1].memory_address=chunks[2].memory_address;
    assert(!layout());
    chunks[1].memory_address=(void *)0x7ffff000;
    assert(!layout());
    chunks[1].memory_address=(void *)0x10000000;
    assert(!layout());
    chunks[1].memory_address=(void *)0x50000000;
    assert(layout()==2);
    chunks[1].size--;
    assert(!layout());
    chunks[1].size++;
    chunks[1].mem_type=1;
    assert(!layout());
    chunks[1].mem_type=0;
    chunks[2].next=&chunks[0].prev;
    assert(!layout());
    chunks[2].next=&suite.last_chunk;
    suite.num_chunks=LJ_SHOOT_CHUNKS+1;
    assert(!layout());
    suite.num_chunks=3;
    chunks[0].next=NULL;
    assert(!layout());
    return 0;
}
