/* Dedicated synthetic source. Never read capture buffers, install hooks,
 * or start tasks. Hold at most one allocation until explicit release,
 * send failure, module shutdown, or the request limit. */
#define REUSE 0x424f0000u
#define WIDE10_BYTES (4960u * 2616u * 10u / 8u)
#define PATTERN 0x5d4b1330u
static uint32_t *source;
static unsigned capacity, remaining;
static taskload_t loads[TSKMON_MAX_TASKS];
static uint32_t sampled_at;

static void release_source(void)
{
    if (source) fio_free(source);
    source = NULL;
    remaining = capacity = 0;
    sampled_at = 0;
}

/* DryOS scheduler accounting for the ML core only. tskmon_update_loads
 * resets the shared interval. Report raw microseconds, not its scaled CPU
 * estimate (which overflows for long intervals). */
static void sample_tasks(struct ptp_msg *r)
{
    unsigned now = get_us_clock();
    unsigned elapsed = now - sampled_at;
    if (elapsed < 100000u) return;
    tskmon_update_loads(loads);
    sampled_at = now;
    unsigned total = 0, idle = 0, power = 0;
    for (unsigned i = 0; i < TSKMON_MAX_TASKS; ++i)
    {
        unsigned us = loads[i].microseconds;
        total += us;
        if (!us || i == TSKMON_MAX_TASKS-1) continue;
        const char *name = get_task_name_from_id(i);
        if (name && !strcmp(name, "idle")) idle += us;
        if (name && !strcmp(name, "PowerMgr")) power += us;
    }
    r->param[0] = elapsed;
    r->param[1] = total;
    r->param[2] = idle;
    r->param[3] = power;
    unsigned task = get_current_task_id() & 255;
    r->param[4] = task < TSKMON_MAX_TASKS-1 ? loads[task].microseconds : ~0u;
    r->param_count = 5;
}

static int reuse_request(struct ptp_context *ctx, uint32_t page, struct ptp_msg *r)
{
    unsigned cmd = page & 65535;
    if (!cmd) { release_source(); return 1; }
    if (RECORDING || !ctx->send_data) { release_source(); return 0; }
    if (cmd == 14) /* Optional exact-length synthetic frame support. */
    {
        r->param[0] = page;
        r->param[1] = WIDE10_BYTES;
        r->param_count = 2;
        return 1;
    }
    if (cmd == 1 || cmd == 2 || cmd == 4)
    {
        release_source();
        capacity = cmd << 20;
        unsigned bytes = capacity + 16384;
        source = fio_malloc(bytes);
        if (!source) { release_source(); return 0; }
        for (unsigned i = 0; i < bytes/4; i++)
            source[i] = PATTERN ^ (i * 0x9e3779b1u);
        remaining = 512;
        sampled_at = get_us_clock();
        r->param[0] = page;
        r->param[1] = capacity;
        r->param_count = 2;
        return 1;
    }
    if (!source) return 0;
    if (cmd == 8)
    {
        sample_tasks(r);
        return r->param_count == 5;
    }
    unsigned shift = (cmd >> 4) & 15, mode = cmd & 15;
    if (shift > 6 || mode < 1 || mode > 4 || (mode == 4 && shift != 6) || !(cmd >> 8)) return 0;
    unsigned total = mode == 4 ? WIDE10_BYTES : 1u << (18 + 2*mode);
    unsigned part = 65536u << shift;
    if (part > capacity || part > total) return 0;
    uint32_t start = get_us_clock();
    unsigned calls = (total + part - 1) >> (16 + shift);
    for (unsigned i = 0; i < calls; ++i)
    {
        /* Unique offset per part and seed. Max end: capacity + 510*32. */
        uint32_t *p = source + 8*((cmd >> 8) + i);
        unsigned len = i+1 == calls ? total - i*part : part;
        if (ctx->send_data(ctx->handle, p, len, i ? 0 : total, 0, 0, 0))
        {
            release_source();
            return 0;
        }
    }
    r->param[0] = page;
    r->param[1] = total;
    r->param[2] = get_us_clock() - start;
    r->param[3] = calls;
    r->param[4] = !!lv;
    r->param_count = 5;
    if (!--remaining) release_source();
    return 1;
}
