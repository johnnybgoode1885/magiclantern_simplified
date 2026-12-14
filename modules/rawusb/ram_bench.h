/* Synchronous, bounded synthetic transfers. No capture buffers or file I/O.
 * Page 0x5542ssnn: ss = request seed, nn selects 64 KiB, 1, 4 or 16 MiB.
 * Slide a 64 KiB window by one cache line per part so reordering is visible.
 * Leave the entire source immutable until the last synchronous send returns. */
#define RAWUSB_RAM_PAGE 0x55420000u
#define RAWUSB_RAM_CAP  1024u

static int rawusb_ram_bench(struct ptp_context *ctx, uint32_t page, struct ptp_msg *resp)
{
    static const unsigned parts[] = {1, 16, 64, 256};
    unsigned mode = page & 255;
    if ((page & 0xffff0000u) != RAWUSB_RAM_PAGE || mode >= 4 ||
        !ctx->send_data || rawusb_mlv_busy() || usb_transition_active ||
        rawprobe_running || rawusb_stopping)
        return 0;

    unsigned n = parts[mode], chunk = 65536, bytes = chunk + 32 * (n - 1);
    uint32_t *data = fio_malloc(bytes);
    if (!data)
        return 0;
    for (unsigned i = 0; i < bytes / 4; ++i)
        data[i] = page ^ (i * 0x9e3779b1u);

    uint32_t started = get_us_clock(), longest = 0;
    int ok = 1;
    for (unsigned i = 0; i < n; ++i)
    {
        uint32_t before = get_us_clock();
        if (ctx->send_data(ctx->handle, data + 8*i, chunk, i ? 0 : n*chunk, 0, 0, 0))
        {
            ok = 0;
            break;
        }
        uint32_t elapsed = get_us_clock() - before;
        if (elapsed > longest)
            longest = elapsed;
    }
    resp->param[0] = page;
    resp->param[1] = n * chunk;
    resp->param[2] = get_us_clock() - started;
    resp->param[3] = longest;
    resp->param[4] = !!lv;
    resp->param_count = ok ? 5 : 0;
    fio_free(data);
    return ok;
}
