/* 5D4.133 idle 4K25. Single batch per load. No access to leased payloads.
 * Persistent callback storage survives timeouts. Restart after test. */
#ifndef MOCK_SRM
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"


extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);

#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x464c0000
#define MAX_GRANTS 4
#define ROWS (4 + 2 * MAX_GRANTS)
#define SRM_CONTEXT 0x00005160
#define SRM_FLAGS 0x00008b84
#define LVPATH_FIFO_H (0x1362c + 0x2c)
#ifndef MOCK_SRM
#define REQUEST_FIRST_JOB 0xfe485e13
#define RELEASE_FIRST_JOB 0xfe488703
#endif
#define WAIT_MS 1500
#define EMPTY 0xffffffff

static uint32_t page[ROWS][3];
static unsigned int next_row;
/* slots[2*i], slots[2*i+1]: grant i (base,size); release slots after that. */
#define SLOT_WORDS (4 * MAX_GRANTS)
static volatile uint32_t *slots;

static int valid_ram(uint32_t a, uint32_t size)
{
    uint32_t p = a & 0x3fffffff;
    return (a & 0x80000003) == 0 && p >= 0x10000 && p <= 0x04000000 - size;
}

#ifndef MOCK_SRM
static int rom_matches(void)
{
    static const uint8_t entry[8] = {0x2d, 0xe9, 0xfc, 0x41, 0x06, 0x46, 0x0f, 0x46};
    return !memcmp((const void *)(REQUEST_FIRST_JOB - 1), entry, 8) &&
           !memcmp((const void *)(RELEASE_FIRST_JOB - 1), entry, 8) &&
           WORD(0xfe48b3b4) == SRM_CONTEXT && WORD(0xfe42e354) + 0x5c == SRM_FLAGS;
}

static void (*stub(void))(void) { return (void (*)(void))((uint32_t)&slots[SLOT_WORDS] | 1); }

static int make_stub(void)
{
    if (slots)
        return 1;
    uint32_t bytes = SLOT_WORDS * 4 + 16;
    uint16_t *mem = malloc(bytes); /* intentionally never freed */
    if (!mem)
        return 0;
    slots = (volatile uint32_t *)mem;
    for (unsigned i = 0; i < SLOT_WORDS; ++i)
        slots[i] = EMPTY;
    uint16_t *code = (uint16_t *)&slots[SLOT_WORDS];
    code[0] = 0xe9c0; code[1] = 0x1200; /* strd r1, r2, [r0] */
    code[2] = 0x4770; code[3] = 0xbf00; /* bx lr */
    dcache_clean((uint32_t)mem, bytes);
    icache_invalidate((uint32_t)mem, bytes);
    return 1;
}

#endif
static unsigned int count_list(uint32_t head)
{
    unsigned int n = 0;
    for (uint32_t node = WORD(head + 4); node != head; node = WORD(node + 4)) {
        if (!valid_ram(node, 0x1c) || ++n > 64)
            return 0xff;
    }
    return n;
}

static int wait_for(volatile uint32_t *slot, uint32_t *elapsed)
{
    uint32_t start = get_ms_clock();
    while (*slot == EMPTY) {
        if ((uint32_t)get_ms_clock() - start > WAIT_MS)
            return 0;
        msleep(2);
    }
    *elapsed = (uint32_t)get_ms_clock() - start;
    return 1;
}

static int release_one(unsigned i, uint32_t *ms)
{
    void (*release)(uint32_t, void (*)(void), volatile uint32_t *) = (void *)RELEASE_FIRST_JOB;
    volatile uint32_t *done = &slots[2 * MAX_GRANTS + 2 * i];
    done[0] = done[1] = EMPTY;
    release(slots[2 * i], stub(), done);
    if (!wait_for(done, ms))
        return 0;
    slots[2 * i] = slots[2 * i + 1] = EMPTY;
    return 1;
}

static int idle(void)
{
    return lv && is_movie_mode() && video_mode_resolution==3 &&
           video_mode_fps==25 && !RECORDING_STATE &&
           WORD(LVPATH_FIFO_H)==4248 && WORD(SRM_FLAGS)==0x700;
}

static uint32_t state(uint32_t ctx, uint32_t list)
{
    if (!idle() || WORD(SRM_CONTEXT)!=ctx || WORD(ctx+0x78)!=list ||
        WORD(ctx+0x74)!=0x3457b90 || WORD(ctx+0x264)) return EMPTY;
    return count_list(list) | count_list(list+8)<<8;
}

static int distinct(unsigned i, uint32_t a)
{
    if ((a&0xc0000003u)!=0x40000000u || (a&0x3fffffffu)<65536 ||
        (a>>29)!=((a+0x3458000-1)>>29)) return 0;
    for (unsigned j=0;j<i;j++) {
        uint32_t b=page[4+2*j][0];
        if (a<b+0x3458000 && b<a+0x3458000) return 0;
    }
    return 1;
}

static void capture(void)
{
    uint32_t *status=&page[0][1];
    page[0][0]=1;
    *status=1;
    if (!rom_matches()) return;
    page[1][0]=WORD(LVPATH_FIFO_H);
    page[1][1]=video_mode_resolution | video_mode_fps<<8 | RECORDING_STATE<<24;
    page[1][2]=WORD(SRM_FLAGS);
    *status=2;
    if (!idle()) return;
    uint32_t ctx=WORD(SRM_CONTEXT);
    *status=4;
    if (ctx>=0x4000000 || !valid_ram(ctx,0x268)) return;
    uint32_t list=WORD(ctx+0x78);
    if (list>=0x4000000 || !valid_ram(list,16)) return;
    page[2][0]=ctx;
    page[2][1]=WORD(ctx+0x74);
    page[2][2]=state(ctx,list);
    if (page[2][2]!=0x400) return;
    *status=8;
    if (!make_stub()) return;
    *status=0;
    unsigned held=0;
    void (*request)(void (*)(void),volatile uint32_t *)=(void *)REQUEST_FIRST_JOB;
    for (unsigned i=0;i<MAX_GRANTS;i++) {
        if (state(ctx,list)!=(i | ((4-i)<<8))) { *status|=16; break; }
        uint32_t *r=page[4+2*i];
        request(stub(),&slots[2*i]);
        if (!wait_for(&slots[2*i],&r[2])) { *status|=32; break; }
        r[0]=slots[2*i];
        r[1]=slots[2*i+1];
        /* Never forward a duplicate or malformed pointer to the ROM. */
        if (!distinct(i,r[0])) { *status|=64; break; }
        held++;
        page[5+2*i][0]=state(ctx,list);
        if (r[1]!=0x3458000 || page[5+2*i][0]!=(held | ((4-held)<<8))) {
            *status|=128;
            break;
        }
    }
    page[0][2]=held;
    for (unsigned i=held;i-- >0;) {
        uint32_t *r=page[5+2*i];
        if (!release_one(i,&r[1])) { *status|=256; continue; }
        r[1]|=0x80000000u;
        r[2]=state(ctx,list);
        if (r[2]!=(i | ((4-i)<<8))) *status|=512;
    }
    page[3][0]=WORD(SRM_FLAGS);
    page[3][1]=state(ctx,list);
    page[3][2]=RECORDING_STATE;
    if (page[3][1]!=0x400) *status|=1024;
}

void rawprobe_run(uint32_t result[4])
{
    static unsigned captured;
    if (!captured) { captured=1; capture(); }
    result[0]=ROW_TAG|next_row;
    memcpy(result+1,page[next_row],sizeof(page[next_row]));
    if (++next_row==ROWS) next_row=0;
}
