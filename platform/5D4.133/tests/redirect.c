/* Run the actual redirect wrappers against synchronous Canon stand-ins. */
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define RECORDING_H264_STARTED 1
#define RECORDING_CUSTOM 0
#define BAYER_TRACE_LIMIT 16
static uint32_t now,locked,change,root;
static uint32_t bayer_trace[BAYER_TRACE_LIMIT][2],reader_start_trace[BAYER_TRACE_LIMIT][2];
static uint32_t bayer_trace_count,reader_start_count;
static int bayer_trace_active=1,reader_start_active=1;
static uint32_t *reader_stage_root=&root, reader_start_fsm=0x8000;
static uint32_t mock_stage[9];
static uint32_t cli(void) { assert(!locked); return locked=1; }
static void sei(uint32_t irq) { assert(locked && irq); locked=0; }
static int redirect_hooks_installed(void) { return locked; }
static uint32_t get_us_clock(void) { return now; }

/* recorder pool */

static int canon_bayer_raw_update(void *request)
{
    uint32_t *address=(uint32_t *)request+0x70/4;
    assert(!locked && *address==rec_buffers[0].address);
    if (change==1) *address=pepper_source[1];
    return 42;
}

static int canon_4k_reader_stage_start(uint32_t a,uint32_t b,uint32_t flags)
{
    assert(!locked && mock_stage[8]==rec_buffers[0].address);
    if (change==1) mock_stage[8]=pepper_source[1];
    if (change==2) root+=64;
    return 43;
}

/* wrappers */

int main(void)
{
    uint32_t request[32]={0};
    rec_buffer_count=rec_active=1;
    rec_buffers[0].address=0x41000000;
    for (change=0;change<3;change++)
    {
        root=0x10000;
        mock_stage[2]=reader_start_fsm;
        mock_stage[6]=1;
        request[0x70/4]=mock_stage[8]=pepper_source[0];
        now=UINT32_MAX-10000;
        assert(trace_bayer_update(request)==42 && !locked);
        assert(request[0x70/4]==pepper_source[change==1]);
        now+=52000;
        assert(trace_4k_reader_start(0,0,4)==43 && !locked);
        assert(mock_stage[8]==(change==2 ? rec_buffers[0].address : pepper_source[change==1]));
        rec_reader_complete(0x1000000+PEPPER_BYTES);
        assert(rec_buffers[0].state==REC_DONE && rec_queue[rec_queue_head++]==0);
        rec_buffers[0].state=REC_FREE;
    }
    puts("4K writer and reader restore, changed address, replaced stage and timer wrap passed");
}
