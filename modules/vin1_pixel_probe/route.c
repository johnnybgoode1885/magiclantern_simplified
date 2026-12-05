/* RAM only. Capture one Vin1 stripe from Canon-owned Scrlt1 into owned memory. */
#include "dryos.h"
#include "propvalues.h"
#include "vin_sync.h"
#include "vin_buffer_layout.h"
#include "vin_plane_channels.h"
#include "vin_graph_lock.h"
#include "vin1_setup.h"
#include "vin1_frame_end.h"
#include "vin_irq_guard.h"
#include "native_4k_resources.h"
#ifdef PREFLIGHT_REPLAY
extern void *preflight_api(uint32_t);
#define API(a) preflight_api(a)
#else
#define API(a) ((void *)(a))
#endif
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define EMPTY 0xffffffffu
#define TAG 0x56570000u
#define DIAG_ROWS 40
#define SAMPLE_BYTES 15360
#define ROWS (DIAG_ROWS+SAMPLE_BYTES/12)
const uint32_t rawprobe_abi=1;
extern void dcache_clean(uint32_t,uint32_t);
extern void icache_invalidate(uint32_t,uint32_t);
static uint32_t rows[ROWS][3];
static unsigned row,done;
static volatile uint32_t *slots;
enum { ROM_OK=1,PRIVATE_OK=2,GRANT_OK=4,LAYOUT_OK=8,RELEASED=16,
       DESTROYED=32,ALLOC_READY=64,GLOBAL_READY=128,ARENA_ROUNDTRIP=256 };
enum { BAD_ROM=1,BAD_MODE,NO_CALLBACK,BAD_SRM,NO_FREE,GRANT_TIMEOUT,
       BAD_LAYOUT,RELEASE_TIMEOUT,PRIVATE_ERROR,DESTROY_ERROR,BAD_GUARD,ARENA_UNSAFE,ARENA_OPEN,ARENA_CLOSE,ARENA_RESTORE,PIXEL_PREREQ,PIXEL_ALLOC,PIXEL_LOCK,PIXEL_SETUP,PIXEL_WAIT,PIXEL_STOP,PIXEL_IRQ,PIXEL_OWNER,PIXEL_GUARD,PIXEL_FREE };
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
static int event_clear(uint32_t h,uint32_t mask)
{ int (*f)(uint32_t,uint32_t)=API(0xfe43516c); return f(h,mask); }
static int sem_take(uint32_t h,uint32_t timeout)
{ int (*f)(uint32_t,uint32_t)=API(0xfe4351fc); return f(h,timeout); }
static int sem_give(uint32_t h)
{ int (*f)(uint32_t)=API(0xfe4351b4); return f(h); }
static uint32_t status_read(unsigned i) { return W(0xd2022078+i*0x80); }
static uint32_t now_ms(void) { return (uint32_t)get_ms_clock(); }
static void yield_poll(void) { msleep(1); }
static const struct vin_sync_ops ops={
    .create_sem=sem_create,.create_event=event_create,
    .delete_sem=sem_delete,.delete_event=event_delete,
    .read_event=event_read,.clear_event=event_clear,.read_vin_status=status_read,
    .now_ms=now_ms,.yield=yield_poll,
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

static struct vin_graph_locks graph_locks;
static struct vin_irq_guard irq_guard;
static struct vin_plane_channels plane_channels;
static struct vin1_setup_state setup_state;
static struct vin1_end_state end_state;
static uint32_t pixel_descriptor[0x228/4] __attribute__((aligned(32)));
static volatile uint32_t *const vin1=(void *)0x3cd60;
static const struct vin_lock_ops graph_lock_ops={sem_take,sem_give};
static uint32_t irq_enter(void) { uint32_t (*f)(void)=API(0xfe4350b4); return f(); }
static void irq_leave(uint32_t cookie) { void (*f)(uint32_t)=API(0xfe434af7); f(cookie); }
static uint32_t mask_read(void) { return W(0xd20207bc); }
static void mask_write(uint32_t v) { W(0xd20207bc)=v; }
static uint32_t pending_read(void) { return W(0xd2020790); }
static void pending_ack(uint32_t bits) { void (*f)(uint32_t)=API(0xfe252057); f(bits); }
static const struct vin_irq_ops irq_ops={mask_read,mask_write,pending_read,pending_ack};
static int guarded_mask(void)
{ uint32_t c=irq_enter(); int r=vin_irq_mask(&irq_guard,&irq_ops); irq_leave(c); return r; }
static int guarded_quiet(void)
{ uint32_t c=irq_enter(); int r=vin_irq_quiet(&irq_guard,&irq_ops); irq_leave(c); return r; }
static int guarded_restore(void)
{ uint32_t c=irq_enter(); int r=vin_irq_restore(&irq_guard,&irq_ops,1); irq_leave(c); return r; }
static uint32_t channel_allocate(uint32_t mode,uint32_t pitch,uint32_t base)
{ uint32_t (*f)(uint32_t,uint32_t,uint32_t)=API(0xfe23264b); return f(mode,pitch,base); }
static int channel_release(uint32_t channel)
{
    void (*f)(uint32_t)=API(0xfe2340c5); f(channel);
    return *(volatile uint8_t *)(uintptr_t)(W(0xf9c0)+channel-90)!=0;
}
static const struct vin_plane_ops plane_ops={sem_take,sem_give,channel_allocate,channel_release};
static int setup_global(uint32_t *word) { return event_read(W(0xf9cc),word); }
static int setup_bind(volatile uint32_t *n,uint32_t owner,uint32_t *desc)
{
    int (*f)(volatile uint32_t *,uint32_t,uint32_t *,const void *,const void *,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t)=API(0xfe23838f);
    return f(n,owner,desc,0,0,0,0,2048,2160,2);
}
static int setup_pending(uint32_t *g,uint32_t bits)
{ int (*f)(uint32_t *,uint32_t)=API(0xfe234525); return f(g,bits); }
static int setup_current(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe238051); return f(n,owner); }
static int setup_clear(uint32_t *g,uint32_t index)
{ int (*f)(uint32_t *,uint32_t)=API(0xfe2341c1); return f(g,index); }
static int setup_connection(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe237fdb); return f(n,owner); }
static int setup_start(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe23864d); return f(n,owner); }
static int setup_activate(uint32_t *g)
{ int (*f)(uint32_t *)=API(0xfe2344f9); return f(g); }
static int setup_advance(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe2385e3); return f(n,owner); }
static const struct vin1_setup_ops setup_ops={setup_global,setup_bind,setup_pending,setup_current,
    setup_clear,setup_connection,setup_start,setup_activate,setup_advance};
static int end_pcd(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe238aad); return f(n,owner); }
static int end_gv(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe2389b7); return f(n,owner); }
static int end_padding(volatile uint32_t *n,uint32_t owner)
{ int (*f)(volatile uint32_t *,uint32_t)=API(0xfe23881d); return f(n,owner); }
static void disable_front(void)
{ void (*f)(uint32_t,uint32_t,uint32_t,uint32_t)=API(0xfe239495); f(1,0,0,1); }
static void drain_gate(uint32_t value)
{ void (*f)(uint32_t,uint32_t)=API(0xfe238e9d); f(1,value); }
static void drain_control(uint32_t enabled,uint32_t pulse)
{ void (*f)(uint32_t,uint32_t,uint32_t)=API(0xfe2392bd); f(1,enabled,pulse); }
static uint32_t drain_status(void) { return W(0xd20220f8); }
static const struct vin1_end_ops end_ops={end_pcd,end_gv,end_padding,disable_front};
static const struct vin1_drain_ops drain_ops={drain_gate,drain_control,drain_status,now_ms,yield_poll};
static int graph_acquire(void)
{
    int r=vin_graph_lock(&graph_locks,&graph_lock_ops,sync_context.graph[1],W(0x98c0));
    rows[27][0]=(uint32_t)r; rows[27][1]=graph_locks.held; rows[27][2]=graph_locks.uncertain;
    return r;
}
static int graph_release(void)
{
    int r=vin_graph_unlock(&graph_locks,&graph_lock_ops);
    rows[27][0]=(uint32_t)r; rows[27][1]=graph_locks.held; rows[27][2]=graph_locks.uncertain;
    return r;
}
static int upstream_matches(void)
{
    unsigned bad=0;
    for (unsigned i=0;i<sizeof(native_upstream)/sizeof(native_upstream[0]);++i)
        for (unsigned j=1;j<4;++j) bad+=W(native_upstream[i][0]+4*j)!=native_upstream[i][j];
    rows[29][0]=bad;
    rows[29][1]=W(0xd2123a0c); rows[29][2]=W(0xd2123a28);
    return !bad && rows[29][1]==6 && rows[29][2]==0x086f080f && W(0xd2123b28)==0x086f080f;
}
static int owned_range(uint32_t value,uint32_t size,uint32_t base,uint32_t bytes)
{
    return !(value&0x80000000u) && (value&0x3fffffffu)>=base && size<=bytes &&
           (value&0x3fffffffu)<=base+bytes-size;
}
static void save_samples(const uint32_t bases[3],const uint32_t sizes[3])
{
    uint8_t *samples=(void *)&rows[DIAG_ROWS];
    for (unsigned p=0;p<3;++p) {
        volatile uint32_t *words=(void *)(uintptr_t)(bases[p]|0x40000000u);
        uint32_t changed=0,hash=2166136261u;
        for (uint32_t i=0;i<sizes[p]/4;++i) {
            uint32_t value=words[i]; changed+=value!=0xa5a5a5a5u; hash=(hash^value)*16777619u;
        }
        rows[21+p][0]=changed; rows[21+p][1]=hash;
        rows[21+p][2]=(W((bases[p]-4)|0x40000000u)!=0xc15a5a3cu)+
                       (W((bases[p]+sizes[p])|0x40000000u)!=0x3ca5a51cu);
        memcpy(samples+p*4096,(const void *)(uintptr_t)(bases[p]|0x40000000u),4096);
    }
    volatile uint8_t *y=(void *)(uintptr_t)(bases[0]|0x40000000u);
    volatile uint8_t *uv=(void *)(uintptr_t)(bases[1]|0x40000000u);
    volatile uint8_t *reduced=(void *)(uintptr_t)(bases[2]|0x40000000u);
    for (unsigned r=0;r<36;++r) for (unsigned c=0;c<64;++c)
        samples[12288+r*64+c]=y[(r*2160/36)*4096+c*2048/64];
    for (unsigned r=0;r<16;++r) for (unsigned c=0;c<16;++c) {
        unsigned at=r*16+c;
        unsigned offset=(r*1080/16)*4096+2*(c*1024/16);
        samples[14592+2*at]=uv[offset]; samples[14592+2*at+1]=uv[offset+1];
        samples[15104+at]=reduced[(r*1080/16)*1024+c*1024/16];
    }
    rows[32][0]=4096; rows[32][1]=12288; rows[32][2]=SAMPLE_BYTES;
    rows[33][0]=2048; rows[33][1]=2160; rows[33][2]=0x01080420;
}
/* A zero safe_close return retains all globally referenced memory until restart. */
static int pixel_capture(uint32_t arena_base,uint32_t arena_size,int *safe_close)
{
    uint32_t allocations[3]={0},bases[3]={0};
    const uint32_t sizes[3]={0x880000,0x440000,0x110000},pitches[3]={4096,4096,1024};
    const uint32_t owner=(uint32_t)(uintptr_t)sync_context.graph;
    uint32_t *banks=(void *)(uintptr_t)W(0xf9bc);
    uint32_t initial_heap[2]={0},final_heap[2]={0};
    void *heap=0;
    int error=0;
    *safe_close=1;
    rows[31][0]=W(0x98c0);
    if (!vin_valid_handle(rows[31][0]) || vin1[2] || !upstream_matches()) return PIXEL_PREREQ;
    if (!owned_range((uint32_t)(uintptr_t)banks,8,arena_base,arena_size) ||
        !owned_range(W(0xf9c4),272,arena_base,arena_size)) {
        *safe_close=0; return PIXEL_PREREQ;
    }
    uint32_t (*reserve)(void *,uint32_t,uint32_t)=API(0xfe232757);
    void (*free_heap)(void *,uint32_t)=API(0xfe23279b);
    if (sem_take(W(0xf9b4),20)) { *safe_close=0; return PIXEL_LOCK; }
    if (banks[0]!=1 || !owned_range(banks[1],8,arena_base,arena_size) ||
        !owned_range(W(banks[1]),44,arena_base,arena_size)) {
        *safe_close=0;
        if (sem_give(W(0xf9b4))) return PIXEL_LOCK;
        return PIXEL_PREREQ;
    }
    heap=(void *)(uintptr_t)W(banks[1]);
    void (*heap_info)(void *,uint32_t *)=API(0xfe222b11);
    heap_info(heap,initial_heap);
    rows[34][0]=initial_heap[0]; rows[34][1]=initial_heap[1];
    for (unsigned p=0;p<3;++p) {
        allocations[p]=reserve(banks,0,sizes[p]+0x10000);
        if (!allocations[p]) { error=PIXEL_ALLOC; break; }
        if (!owned_range(allocations[p],sizes[p]+0x10000,arena_base,arena_size) || allocations[p]&0x7fff) {
            error=PIXEL_ALLOC; *safe_close=0; break;
        }
        bases[p]=(allocations[p]&0x3fffffffu)+0x8000;
        rows[30][p]=allocations[p];
        rows[18+p][0]=bases[p]; rows[18+p][1]=sizes[p];
    }
    if (sem_give(W(0xf9b4))) { *safe_close=0; return PIXEL_LOCK; }
    if (!*safe_close) return error;
    if (error) goto heaps;
    for (unsigned p=0;p<3;++p) {
        memset((void *)(uintptr_t)(bases[p]|0x40000000u),0xa5,sizes[p]);
        W((bases[p]-4)|0x40000000u)=0xc15a5a3cu;
        W((bases[p]+sizes[p])|0x40000000u)=0x3ca5a51cu;
    }
    if (vin_planes_acquire(&plane_channels,&plane_ops,W(0xf9b4),bases,pitches)) {
        error=PIXEL_ALLOC; goto channels;
    }
    uint32_t *desc=pixel_descriptor;
    desc[0]=0x4d525643; desc[1]=0x01080420;
    desc[3]=2048u<<16; desc[4]=4096u<<16|2160; desc[5]=2176;
    desc[0x24/4]=1088u<<16|4096; desc[0x3c/4]=0xff;
    desc[0x44/4]=1088u<<16|1024; desc[0x58/4]=(uint32_t)(uintptr_t)desc+0x5c;
    for (unsigned p=0;p<3;++p) {
        unsigned at=p==0 ? 0x18 : p==1 ? 0x28 : 0x48;
        desc[at/4]=bases[p]; desc[at/4+1]=plane_channels.id[p]; rows[18+p][2]=plane_channels.id[p];
    }
    if (graph_acquire()) { error=PIXEL_LOCK; goto channels; }
    if (vin1[2] || !upstream_matches()) { error=PIXEL_PREREQ; goto unlock; }
    if (guarded_mask()) { error=PIXEL_IRQ; *safe_close=0; goto unlock; }
    rows[28][0]=irq_guard.saved_bits;
    int (*claim)(volatile uint32_t *,uint32_t)=API(0xfe237e41);
    int (*connect)(volatile uint32_t *,uint32_t,uint32_t)=API(0xfe237f55);
    if (claim(vin1,owner) || vin1[2]!=owner) { error=PIXEL_OWNER; *safe_close=0; goto unlock; }
    sync_context.owned_vins=2;
    if (connect(vin1,owner,0x05000001)) { error=PIXEL_SETUP; goto stop; }
    ((uint8_t *)sync_context.graph)[17]=1;
    if (guarded_quiet()) { error=PIXEL_IRQ; goto stop; }
    if (vin1_setup(&setup_state,sync_context.graph,vin1,desc,&setup_ops)) { error=PIXEL_SETUP; goto stop; }
    rows[17][2]|=1;
    {
        uint32_t cookie=irq_enter(); mask_write(mask_read()|VIN1_IRQ_BITS); irq_leave(cookie);
    }
    if (graph_release()) { error=PIXEL_LOCK; *safe_close=0; goto channels; }
    {
        uint32_t start=now_ms(),observed=0;
        int result=vin_poll_outputs(&sync_context,0x200000,500,1000,&ops,&observed);
        rows[24][0]=(uint32_t)result; rows[24][1]=observed; rows[24][2]=now_ms()-start;
        if (result) error=PIXEL_WAIT; else rows[17][2]|=2;
    }
    if (graph_acquire()) { error=PIXEL_LOCK; *safe_close=0; goto channels; }
stop:
    if (guarded_quiet()) { error=PIXEL_IRQ; *safe_close=0; goto unlock; }
    if (setup_state.started) {
        int result=vin1_frame_end(&end_state,vin1,owner,desc,&end_ops,&drain_ops,250,500);
        rows[26][0]=(uint32_t)result; rows[26][1]=end_state.phase; rows[26][2]=end_state.drain.last_status;
        if (result) { error=PIXEL_STOP; *safe_close=0; goto unlock; }
        int (*global_vend)(uint32_t *,uint32_t)=API(0xfe2341f3);
        if (global_vend(sync_context.graph,1)) { error=PIXEL_STOP; *safe_close=0; goto unlock; }
        rows[17][2]|=4;
    }
    {
        int (*release)(volatile uint32_t *,uint32_t)=API(0xfe237eaf);
        if (release(vin1,owner) || vin1[2]) { error=PIXEL_OWNER; *safe_close=0; goto unlock; }
        if (guarded_quiet()) { error=PIXEL_IRQ; *safe_close=0; goto unlock; }
        sync_context.owned_vins=0; rows[17][2]|=8;
    }
unlock:
    if (graph_release()) { error=PIXEL_LOCK; *safe_close=0; }
    if (!*safe_close || sync_context.owned_vins || graph_locks.uncertain) goto retained;
    if (setup_state.complete) {
        save_samples(bases,sizes); rows[17][2]|=32;
        if (rows[21][2] || rows[22][2] || rows[23][2]) error=PIXEL_GUARD;
        else rows[17][2]|=64;
    }
channels:
    if (!*safe_close || sync_context.owned_vins || graph_locks.uncertain || plane_channels.lock_uncertain) {
        *safe_close=0; goto retained;
    }
    if (vin_planes_release(&plane_channels,&plane_ops,W(0xf9b4),1)) {
        error=PIXEL_FREE; *safe_close=0; goto retained;
    }
    rows[17][2]|=16;
heaps:
    if (sem_take(W(0xf9b4),20)) { error=PIXEL_LOCK; *safe_close=0; goto retained; }
    for (unsigned p=3;p;--p) if (allocations[p-1]) free_heap(banks,allocations[p-1]);
    heap_info(heap,final_heap);
    rows[35][0]=final_heap[0]; rows[35][1]=final_heap[1];
    if (final_heap[0]!=initial_heap[0] || final_heap[1]!=initial_heap[1]) {
        error=PIXEL_FREE; *safe_close=0;
    }
    for (unsigned i=0;i<68;++i) {
        rows[36][0]+=*(volatile uint8_t *)(uintptr_t)(W(0xf9c0)+i)!=0;
        rows[36][1]+=W(W(0xf9c4)+4*i)!=0;
    }
    if (rows[36][0] || rows[36][1]) { error=PIXEL_FREE; *safe_close=0; }
    if (sem_give(W(0xf9b4))) { error=PIXEL_LOCK; *safe_close=0; }
retained:
    rows[25][0]=(uint32_t)setup_state.last_error; rows[25][1]=setup_state.complete; rows[25][2]=vin1[2];
    if (!upstream_matches()) { error=PIXEL_PREREQ; *safe_close=0; }
    rows[17][0]=error; rows[17][1]=*safe_close;
    return error;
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
    int pixel_safe=0;
    int pixel_error=pixel_capture(region.base,region.size,&pixel_safe);
    rows[17][0]=pixel_error; rows[17][1]=pixel_safe;
    if (!pixel_safe) return pixel_error ? pixel_error : PIXEL_FREE;
    if (pixel_error) error=pixel_error;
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
    if (!lv || !is_movie_mode() || RECORDING_STATE || video_mode_resolution!=3 || video_mode_fps!=25) { error=BAD_MODE; goto out; }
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
    if (graph_locks.held || graph_locks.uncertain || (irq_guard.active && !(flags&RELEASED)))
        result=VS_ATTACHED;
    else result=vin_sync_destroy(&sync_context,&ops);
    rows[6][2]=(uint32_t)result;
    if (!result) {
        flags|=DESTROYED;
        if (irq_guard.active) {
            int irq_result=guarded_restore();
            rows[28][1]=mask_read(); rows[28][2]=pending_read();
            if (irq_result) error=PIXEL_IRQ;
        }
    }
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
