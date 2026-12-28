/* The linker separates persistent state from the data and BSS reset between series.
 * Never reset while a writer or hook might still own a buffer. */
#define KEEP __attribute__((section(".keep")))
static uint32_t nk_pinned KEEP = 0, nk_runs KEEP = 0;
static uint8_t nk_data[1024] KEEP = {0};
extern uint8_t take_bss0[], take_bss1[], take_data0[], take_data1[];
/* Check the semaphore pool before allocation. Exhaustion triggers a camera assertion. */
static uint32_t sem_free(void)
{
    uint32_t m = READ(0x4754), n = READ(0x46ec);
    return m < 4096 && n <= m ? m - n : 0;
}
int night_frames(unsigned frames, const char *file)
{
    if (nk_pinned || report)
        return 65;
    uint32_t n = take_data1 - take_data0;
    if (n > sizeof(nk_data))
        return 65;
    if (!nk_runs)
        memcpy(nk_data, take_data0, n);
    else
    {
        memcpy(take_data0, nk_data, n);
        memset(take_bss0, 0, take_bss1 - take_bss0);
    }
    nk_runs++;
    ns.wanted = frames;
    nbegan = us();
    nstep('c');
    snprintf(ns.name, sizeof(ns.name), "%s", file);
    if (!frames || frames > 1000)
        return ns.error = 70;
    if (sem_free() < 3)
        return ns.error = 69;
    /* Keep the allocation site ID used by ML memory diagnostics. */
#line 24 "burst/electronic/night_api.c"
    if (!(report = fio_malloc(ROWS * 12)))
        return ns.error = 25;
    memset(report, 0, ROWS * 12);
    unsigned e = armed();
    ns.error = e;
    ns.pinned = pinned;
    nstep('t');
    if (pinned)
        nk_pinned = 1; /* the report stays too: the hooks still write to it */
    else
    {
        fio_free(report);
        report = 0;
    }
    return e;
}
const struct night_state *night_frames_state(void)
{
    return &ns;
}
uint32_t night_step(unsigned i)
{
    return i < nstepn ? nstepat[i] : 0;
}
