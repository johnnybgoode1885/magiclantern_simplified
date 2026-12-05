/* RAM only. Bootstrap/close a CVram arena in an owned SRM grant.
 * Read readiness state; never claim Vin, program DMA, or alter Canon routing. */
#include "dryos.h"
#include "propvalues.h"
#include "vin_sync.h"
#include "vin_buffer_layout.h"
#ifdef PREFLIGHT_REPLAY
extern void *preflight_api(uint32_t);
#define API(a) preflight_api(a)
#else
#define API(a) ((void *)(a))
#endif
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffffu
#define TAG 0x56560000u
#define ROWS 17
const uint32_t rawprobe_abi=1;
extern void dcache_clean(uint32_t,uint32_t);
extern void icache_invalidate(uint32_t,uint32_t);
static uint32_t rows[ROWS][3];
static unsigned row,done;
static volatile uint32_t *slots;
enum { ROM_OK=1,PRIVATE_OK=2,GRANT_OK=4,LAYOUT_OK=8,RELEASED=16,
       DESTROYED=32,ALLOC_READY=64,GLOBAL_READY=128,ARENA_ROUNDTRIP=256 };
enum { BAD_ROM=1,BAD_MODE,NO_CALLBACK,BAD_SRM,NO_FREE,GRANT_TIMEOUT,
       BAD_LAYOUT,RELEASE_TIMEOUT,PRIVATE_ERROR,DESTROY_ERROR,BAD_GUARD,ARENA_UNSAFE,ARENA_OPEN,ARENA_CLOSE,ARENA_RESTORE };
static uint32_t sem_create(const char *n,uint32_t v)
{ uint32_t (*f)(const char *,uint32_t)=API(0xfe43506c); return f(n,v); }
static uint32_t event_create(const char *n,uint32_t v)
{ uint32_t (*f)(const char *,uint32_t)=API(0xfe4350dc); return f(n,v); }
static int sem_delete(uint32_t h)
{ int (*f)(uint32_t)=API(0xfe4351cc); return f(h); }
static int event_delete(uint32_t h)
{ int (*f)(uint32_t)=API(0xfe435094); return f(h); }
static int event_read(uint32_t h,uint32_t *v)
{ int (*f)(uint32_t,uint32_t *)=API(0xfe43502c); return f(h,v); }
static const struct vin_sync_ops ops={
    .create_sem=sem_create,.create_event=event_create,
    .delete_sem=sem_delete,.delete_event=event_delete,
};
static struct vin_sync sync_context;
static int valid_ram(uint32_t a,uint32_t size)
{
    uint32_t p=a&0x3fffffff;
    return !(a&0x80000003u) && p>=0x4000 && size<=0x4000000 && p<=0x4000000-size;
}
static int rom_ok(void)
{
    const uint8_t entry[8]={0x2d,0xe9,0xfc,0x41,0x06,0x46,0x0f,0x46};
    return W(0xfe48b3b4)==0x5160 && W(0xfe234554)==0x3c654 &&
           W(0xfe234294)==0xf9cc && W(0xfe4350e0)==0x949 &&
           W(0xfe435098)==0x1959 && W(0xfe4351d0)==0x255 &&
           !memcmp((void *)0xfe485e12,entry,8) && !memcmp((void *)0xfe488702,entry,8);
}
static void (*callback(void))(void)
{ return (void (*)(void))((uint32_t)&slots[8]|1); }
static int callback_init(void)
{
    uint16_t *m=malloc(48);
    if (!m) return 0;
    slots=(volatile uint32_t *)m;
    for (unsigned i=0;i<8;++i) slots[i]=EMPTY;
    uint16_t *code=(uint16_t *)&slots[8];
    code[0]=0xe9c0; code[1]=0x1200; code[2]=0x4770; code[3]=0xbf00;
    /* Kept resident even if an SRM callback is delayed beyond the wait. */
    dcache_clean((uint32_t)m,48); icache_invalidate((uint32_t)m,48);
    return 1;
}
static int wait_callback(volatile uint32_t *p,uint32_t *elapsed)
{
    uint32_t start=get_ms_clock();
    for (unsigned i=0;i<1000;++i) {
        if (*p!=EMPTY) { *elapsed=(uint32_t)get_ms_clock()-start; return 1; }
        if ((uint32_t)get_ms_clock()-start>=1500) break;
        msleep(2);
    }
    *elapsed=(uint32_t)get_ms_clock()-start;
    return 0;
}
static int free_srm_node(uint32_t head)
{
    if (!valid_ram(head,16)) return 0;
    uint32_t node=W(head+4);
    return node!=head && valid_ram(node,0x1c);
}
/* Temporarily initialize only an empty Canon CVram pool in the owned grant.
 * Preserve the independent view lock, and restore shared MemIF configuration.
 * A failed root restore forbids grant release; restart is then required. */
static int arena_roundtrip(uint32_t grant,uint32_t bytes,int *safe_release)
{
    uint32_t original[6];
    for (unsigned i=0;i<6;++i) original[i]=W(0xf9b4+i*4);
    for (unsigned i=0;i<3;++i) {
        rows[14][i]=original[i]; rows[15][i]=original[i+3];
    }
    rows[10][0]=rows[10][1]=EMPTY; /* not attempted, not success */
    rows[11][2]=original[1];
    for (unsigned i=0;i<5;++i)
        if (i!=1 && original[i]) rows[16][0]|=1u<<i;
    if (!(rows[0][2]&GLOBAL_READY)) rows[16][0]|=0x80000000u;
    /* Native pool root is five words. F9C8 is adjacent; preserve/read it,
     * but do not require it zero as an allocator prerequisite. */
    if (rows[16][0]) return ARENA_UNSAFE;
    uint32_t p=grant&0x3fffffff;
    struct { uint32_t base,size; } region;
    region.base=(p+0x1ffff)&~0xffffu;
    region.size=(p+bytes-0x10000-region.base)&~31u;
    struct { uint32_t count; const void *regions; } list={1,&region};
    uint32_t old_setting=W(0xd2030078);
    rows[11][0]=old_setting; rows[11][2]=original[1];
    rows[12][0]=region.base; rows[12][1]=region.size;
    int (*open_pool)(const void *)=API(0xfe2327e3);
    int (*close_pool)(void)=API(0xfe232955);
    *safe_release=0;
    rows[16][1]=1;
    rows[10][0]=(uint32_t)open_pool(&list);
    rows[12][2]=W(0xf9c0); rows[13][0]=W(0xf9b4);
    int error=rows[10][0] ? ARENA_OPEN : 0;
    uint32_t bitmap=W(0xf9c0);
    if (!vin_valid_handle(W(0xf9b4)) || (bitmap&0x80000003u) ||
        (bitmap&0x3fffffffu)<region.base ||
        (bitmap&0x3fffffffu)>region.base+region.size-68) {
        rows[10][1]=EMPTY;
        return ARENA_OPEN;
    }
    for (unsigned i=0;i<68;++i) rows[13][1]+=!*(volatile uint8_t *)(uintptr_t)(bitmap+i);
    if (rows[13][1]!=68) {
        rows[10][1]=EMPTY;
        return ARENA_UNSAFE;
    }
    rows[10][1]=(uint32_t)close_pool();
    if (rows[10][1]) return ARENA_CLOSE;
    unsigned same=1;
    for (unsigned i=0;i<6;++i) same &= W(0xf9b4+i*4)==original[i];
    rows[10][2]=same;
    if (!same) return ARENA_RESTORE;
    W(0xd2030078)=old_setting;
    rows[11][1]=W(0xd2030078);
    if (rows[11][1]!=old_setting) return ARENA_RESTORE;
    *safe_release=1;
    return error;
}
static void capture(void)
{
    uint32_t flags=0,error=0,start=get_ms_clock();
    rows[0][0]=1;
    if (!rom_ok()) { error=BAD_ROM; goto out; }
    flags|=ROM_OK;
    rows[8][0]=W(0x3c828); /* Scrlt1 owner */
    rows[8][1]=W(0x3cd68); /* Vin1 owner */
    rows[8][2]=video_mode_resolution | video_mode_fps<<8;
    if (!lv || !is_movie_mode() || RECORDING_STATE) { error=BAD_MODE; goto out; }
    uint32_t allocator_sem=W(0xf9b4),bitmap=W(0xf9c0);
    rows[4][0]=allocator_sem; rows[4][1]=bitmap;
    if (vin_valid_handle(allocator_sem) && valid_ram(bitmap,68)) {
        for (unsigned i=0;i<68;++i)
            rows[4][2]+=!*(volatile uint8_t *)(uintptr_t)(bitmap+i);
        flags|=ALLOC_READY;
    }
    rows[5][0]=W(0xf9cc);
    if (vin_valid_handle(rows[5][0])) {
        rows[5][2]=event_read(rows[5][0],&rows[5][1]);
        if (!rows[5][2] && rows[5][1]&0x80000000u) flags|=GLOBAL_READY;
    } else rows[5][2]=EMPTY;
    int result=vin_sync_init(&sync_context,&ops,"VinTapPre");
    rows[6][0]=sync_context.graph[1]; rows[6][1]=sync_context.graph[3];
    if (result) { error=PRIVATE_ERROR; goto cleanup; }
    flags|=PRIVATE_OK;
    if (!callback_init()) { error=NO_CALLBACK; goto cleanup; }
    uint32_t ctx=W(0x5160);
    if (!valid_ram(ctx,0x268)) { error=BAD_SRM; goto cleanup; }
    uint32_t recdata=W(ctx+0x78);
    if (!valid_ram(recdata,16) || W(ctx+0x264)) { error=BAD_SRM; goto cleanup; }
    if (!free_srm_node(recdata+8)) { error=NO_FREE; goto cleanup; }
    void (*request)(void (*)(void),volatile uint32_t *)=API(0xfe485e13);
    void (*release)(uint32_t,void (*)(void),volatile uint32_t *)=API(0xfe488703);
    uint32_t elapsed=0;
    request(callback(),slots);
    if (!wait_callback(slots,&elapsed)) { error=GRANT_TIMEOUT; goto cleanup; }
    rows[1][0]=slots[0]; rows[1][1]=slots[1]; rows[1][2]=elapsed;
    flags|=GRANT_OK;
    int safe_release=1;
    struct vin_buffer_layout layout;
    if (vin_buffer_layout(slots[0],slots[1],&layout)) {
        for (unsigned i=0;i<3;++i) {
            rows[2][i]=layout.base[i]; rows[3][i]=layout.size[i];
            uint32_t lo=(layout.base[i]-4)|0x40000000u;
            uint32_t hi=(layout.base[i]+layout.size[i])|0x40000000u;
            W(lo)=0xa5c35a3cu; W(hi)=0x5a3ca5c3u;
            if (W(lo)!=0xa5c35a3cu || W(hi)!=0x5a3ca5c3u) error=BAD_GUARD;
        }
        rows[9][0]=2064; rows[9][1]=2160; rows[9][2]=layout.end-(slots[0]&0x3fffffff);
        if (!error) flags|=LAYOUT_OK;
    } else error=BAD_LAYOUT;
    if (flags&LAYOUT_OK) {
        rows[0][2]=flags;
        int arena_error=arena_roundtrip(slots[0],slots[1],&safe_release);
        if (arena_error) error=arena_error;
        else flags|=ARENA_ROUNDTRIP;
    }
    if (!safe_release) goto cleanup;
    slots[2]=slots[3]=EMPTY;
    release(slots[0],callback(),slots+2);
    if (wait_callback(slots+2,&elapsed)) flags|=RELEASED;
    else error=RELEASE_TIMEOUT;
    rows[7][0]=slots[2]; rows[7][1]=slots[3]; rows[7][2]=elapsed;
cleanup:
    result=vin_sync_destroy(&sync_context,&ops);
    rows[6][2]=(uint32_t)result;
    if (!result) flags|=DESTROYED;
    else error=DESTROY_ERROR;
out:
    rows[0][1]=error; rows[0][2]=flags;
    if (!rows[9][2]) rows[9][2]=(uint32_t)get_ms_clock()-start;
}
void rawprobe_run(uint32_t out[4])
{
    if (!done) { done=1; capture(); }
    out[0]=TAG|row;
    memcpy(out+1,rows[row],12);
    row=(row+1)%ROWS;
}
