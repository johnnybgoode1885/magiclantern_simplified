/* 5D4 1.3.3, one Imac1 preview snapshot per PTP command.
 * This runs in the serialized combined-module handler. No callbacks,
 * locks, allocations or DMA channels survive a completed transaction. */
#ifndef USBPLUS_WEBCAM_H
#define USBPLUS_WEBCAM_H

#define USB_WEBCAM_FRAME 0x57434201u
#ifndef WEBCAM_READ32
#define WEBCAM_READ32(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif

enum { WEBCAM_WIDTH = 900, WEBCAM_PITCH = 928 * 2 };

/* See doc/5d4-research/usb-webcam.md. Never follow arbitrary pointers.
 * Imac1's inline completed descriptor is at node+0x50. The 928x600
 * FHD canvas has 506 active rows in RAM4. The 4K canvas has 475. */
static uint32_t usb_webcam_source(unsigned *rows)
{
    const unsigned node = 0x3c8e4, desc = node + 0x50;
    if (!lv || lv_paused || RECORDING || !is_movie_mode() || gui_menu_shown() ||
        video_mode_fps != 25 || (video_mode_resolution != 0 && video_mode_resolution != 3))
        return 0;
    unsigned canvas = video_mode_resolution == 0 ? 600 : 475;
    if (WEBCAM_READ32(node) != 0x43414d49 || WEBCAM_READ32(node + 4) != 0x07000001 ||
        WEBCAM_READ32(node + 8) != 0x26a6c || WEBCAM_READ32(node + 12) != 13 ||
        WEBCAM_READ32(desc) != 0x5652414d || WEBCAM_READ32(desc + 12) != 0x08040200 ||
        WEBCAM_READ32(desc + 16) != WEBCAM_PITCH / 2 || WEBCAM_READ32(desc + 20) != canvas ||
        WEBCAM_READ32(desc + 28) != desc)
        return 0;
    uint32_t addr = WEBCAM_READ32(desc + 4);
    if (addr != 0x41678800 && addr != 0x417a4800 && addr != 0x418d0800)
        return 0;
    *rows = canvas == 600 ? 506 : 475;
    return addr;
}

static int usb_webcam_frame(struct ptp_context *ctx, struct ptp_msg *reply)
{
    if (!ctx || !ctx->send_data || !reply)
        return 0;
    reply->param_count = 0;
    unsigned rows = 0;
    if (!usb_webcam_source(&rows))
        return 0;
    unsigned size = WEBCAM_PITCH * rows;
    void *allocation = fio_malloc(size + 63);
    if (!allocation) return 0;
    uint8_t *data = (uint8_t *)(((uintptr_t)allocation + 63) & ~(uintptr_t)63);
    int channel = -1, ok = 0;
    if (!hpcopy_reserve(&channel))
    {
        unsigned before = 0, after = 0;
        uint32_t source = usb_webcam_source(&before);
        uint32_t stamp = get_us_clock();
        int copied = source && before == rows &&
            !xdmac_copy_sync(channel, data, (void *)(uintptr_t)source, size);
        int released = !hpcopy_release(channel);
        /* A long copy could span a complete rotation back to the same
         * address. Bound work to less than one frame period at 25 fps. */
        if ((uint32_t)get_us_clock() - stamp >= 35000u) copied = 0;
        if (copied && released)
        {
            uint32_t latest = usb_webcam_source(&after);
            if (latest == source && after == rows)
            {
                /* The right margin is padding. Do not export stale bytes. */
                for (unsigned y = 0; y < rows; ++y)
                    memset(data + y * WEBCAM_PITCH + 2 * WEBCAM_WIDTH, 0,
                           WEBCAM_PITCH - 2 * WEBCAM_WIDTH);
                if (usb_send_buffer(ctx, data, size))
                {
                    reply->param[0] = USB_WEBCAM_FRAME;
                    reply->param[1] = WEBCAM_WIDTH;
                    reply->param[2] = rows;
                    reply->param[3] = WEBCAM_PITCH;
                    reply->param[4] = stamp;
                    reply->param_count = 5;
                    ok = 1;
                }
            }
            else if (latest && after == rows)
            {
                /* Imac advanced during the copy. Host can request a new frame. */
                reply->param[0] = USB_WEBCAM_FRAME;
                reply->param[1] = 0;
                reply->param_count = 2;
                ok = 1;
            }
        }
    }
    fio_free(allocation);
    return ok;
}

#endif
