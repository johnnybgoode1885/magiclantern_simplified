/* Snapshot of the checked FHD copy path in ../usbplus/stream.h.
 * Local to this experiment. No PTP, recording, or DMA configuration changes. */
#pragma once
#define USB_STREAM_GEOM 0x03050e40u
#define USB_STREAM_BYTES (3648u * 774u)
#define USB_STREAM_IDLE_MS 2000u
#define USB_STREAM_POLL_US 180000u
#define USB_STREAM_COPY_US 35000u

/* Only addresses seen alternating in normal 1080p25 hardware traces.
 * Reject other layouts rather than interpreting arbitrary shadow memory. */
#define USB_STREAM_A 0x06201988u
#define USB_STREAM_B 0x3866f648u

#ifndef USB_STREAM_LIVE
#define USB_STREAM_LIVE() (*(const volatile uint32_t *)0xd0026408u & 0x3fffffffu)
#endif

static int usb_stream_ready(void)
{
    return lv && !lv_paused && !ml_shutdown_requested && !RECORDING && is_movie_mode() && !gui_menu_shown() &&
           video_mode_resolution == 0 && video_mode_fps == 25 &&
           shamem_read(0xd0026410u) == USB_STREAM_GEOM;
}

static uint32_t usb_stream_done(uint32_t address)
{
    if (address == USB_STREAM_A + USB_STREAM_BYTES) return USB_STREAM_A;
    if (address == USB_STREAM_B + USB_STREAM_BYTES) return USB_STREAM_B;
    return 0;
}

static int usb_capture_into(uint8_t *frame,uint32_t previous,uint32_t *completed,uint32_t *when,uint32_t *duration)
{
    uint32_t begin = get_us_clock();
    uint32_t base = 0;
    uint32_t stamp = 0;
    /* Never return a stale frame on startup. Observe a change from the
     * initial completed base. Later requests must also alternate. */

    if (!previous) previous = usb_stream_done(USB_STREAM_LIVE());
    for (unsigned tries = 0; tries < 96; tries++)
    {
        if (!usb_stream_ready()) return 0;
        uint32_t shadow = shamem_read(0xd0026408u) & 0x3fffffffu;
        if (shadow != USB_STREAM_A && shadow != USB_STREAM_B) return 0;
        stamp = get_us_clock();
        if (stamp - begin >= USB_STREAM_POLL_US) return 0;
        base = usb_stream_done(USB_STREAM_LIVE());
        if (base && base != previous) break;
        base = 0;
        msleep(2);
    }
    if (!base) return 0;

    int channel = -1;
    if (hpcopy_reserve(&channel)) return 0;
    int error = 1;
    if (usb_stream_ready() && (uint32_t)get_us_clock() - stamp < 5000u &&
        usb_stream_done(USB_STREAM_LIVE()) == base)
    {
        error = xdmac_copy_sync(channel, frame, (void *)(uintptr_t)(base | 0x40000000u),
                                USB_STREAM_BYTES);
    }
    int released = hpcopy_release(channel);
    uint32_t after = USB_STREAM_LIVE();
    uint32_t elapsed = (uint32_t)get_us_clock() - stamp;
    /* One 25 fps frame period is 40 ms. Reject delayed copies, an
     * observed rewrite, a changed mode, or a writer outside the pair. */
    uint32_t peer = base == USB_STREAM_A ? USB_STREAM_B : USB_STREAM_A;
    if (error || released || elapsed >= USB_STREAM_COPY_US || !usb_stream_ready() ||
        (after != base + USB_STREAM_BYTES && (after < peer || after > peer + USB_STREAM_BYTES)))
        return 0;

    *completed=base;*when=stamp;*duration=elapsed;
    return 1;
}

