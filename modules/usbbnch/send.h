/* One immutable private buffer. Keep allocation and generation cost equal
 * for all send sizes so only the number of Canon calls changes. */
#define BENCH_MAGIC 0x424e0000u
#define BENCH_OP 0xa1eb
static int bench_send(struct ptp_context *ctx, uint32_t page, struct ptp_msg *r)
{
    unsigned mode = page & 15, shift = (page >> 4) & 15;
    if ((page >> 16) != (BENCH_MAGIC >> 16) || mode < 1 || mode > 3 ||
        shift > 4 || !ctx->send_data || RECORDING)
        return 0;
    unsigned total = 1u << (18 + 2*mode); /* 1, 4 or 16 MiB */
    unsigned part = 65536u << shift;
    unsigned words = (1024*1024 + 8192)/4;
    uint32_t *buf = fio_malloc(words*4);
    if (!buf) return 0;
    for (unsigned i = 0; i < words; ++i)
        buf[i] = page ^ (i * 0x9e3779b1u);
    if (RECORDING)
    {
        fio_free(buf);
        return 0;
    }
    uint32_t start = get_us_clock(), longest = 0;
    for (unsigned offset = 0, i = 0; offset < total; offset += part, ++i)
    {
        uint32_t t = get_us_clock();
        if (ctx->send_data(ctx->handle, buf + 8*i, part, offset ? 0 : total, 0, 0, 0))
        {
            fio_free(buf);
            return 0;
        }
        uint32_t us = get_us_clock() - t;
        if (us > longest) longest = us;
    }
    r->param[0] = page;
    r->param[1] = total;
    r->param[2] = get_us_clock() - start;
    r->param[3] = longest;
    r->param[4] = !!lv;
    r->param_count = 5;
    fio_free(buf);
    return 1;
}
