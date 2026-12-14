#ifndef USBPLUS_STREAM_H
#define USBPLUS_STREAM_H

/* 5D4 1.3.3 stock 1080p25 idle movie Live View. See mlv_lite_5d4.c,
 * fhd_capture_task. No format changes, EDMAC writes, background task,
 * frame ownership transfer from Canon, or card accesses. Each PTP
 * request holds the combined service lock until its response is sent. */
#define USB_STREAM_PAGE 0x53540000u
#define USB_STREAM_ABI  0x53545201u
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

static struct {
    uint8_t *allocation;
    uint32_t last_ms, last_base, sequence;
} usb_stream;

static int usb_stream_active(void)
{
    return usb_stream.allocation != NULL;
}

static void usb_stream_release(void)
{
    if (usb_stream.allocation) fio_free(usb_stream.allocation);
    usb_stream.allocation = NULL;
    usb_stream.sequence = usb_stream.last_base = 0;
}

static int usb_stream_expired(void)
{
    return usb_stream_active() &&
           (!lv || RECORDING || (uint32_t)get_ms_clock() - usb_stream.last_ms >= USB_STREAM_IDLE_MS);
}

static void usb_stream_poll(void)
{
    if (usb_stream_expired()) usb_stream_release();
}

static int usb_stream_ready(void)
{
    return lv && !RECORDING && is_movie_mode() && !gui_menu_shown() &&
           video_mode_resolution == 0 && video_mode_fps == 25 &&
           shamem_read(0xd0026410u) == USB_STREAM_GEOM;
}

static uint32_t usb_stream_done(uint32_t address)
{
    if (address == USB_STREAM_A + USB_STREAM_BYTES) return USB_STREAM_A;
    if (address == USB_STREAM_B + USB_STREAM_BYTES) return USB_STREAM_B;
    return 0;
}

/* Sample a word from every 64th row plus the final word, avoiding a
 * second full pass on the camera. The host hashes the complete output. */
static uint32_t usb_stream_fingerprint(const uint32_t *words)
{
    uint32_t hash = 2166136261u;
    for (unsigned row = 0; row < 774; row += 64)
        hash = (hash ^ words[row * 912]) * 16777619u;
    return (hash ^ words[USB_STREAM_BYTES / 4 - 1]) * 16777619u;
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

static int usb_stream_frame(struct ptp_context *context, struct ptp_msg *response)
{
    uint8_t *frame = UNCACHEABLE((void *)(((uintptr_t)usb_stream.allocation + 63u)
                                            & ~(uintptr_t)63u));
    uint32_t base,stamp,elapsed;
    if(!usb_capture_into(frame,usb_stream.last_base,&base,&stamp,&elapsed))return 0;
    response->param[0] = USB_STREAM_PAGE | 2;
    response->param[1] = ++usb_stream.sequence;
    response->param[2] = stamp;
    response->param[3] = elapsed;
    response->param[4] = usb_stream_fingerprint((const uint32_t *)frame);
    /* The owned allocation is immutable throughout the synchronous send. */
    if (!usb_send_buffer(context, frame, USB_STREAM_BYTES)) return 0;
    response->param_count = 5;
    usb_stream.last_base = base;
    usb_stream.last_ms = get_ms_clock();
    return 1;
}

static int usb_stream_request(struct ptp_context *context, uint32_t page,
                              struct ptp_msg *response, int allowed)
{
    response->param_count = 0;
    if (page == USB_STREAM_PAGE)
    {
        usb_stream_release();
        response->param[0] = page;
        response->param_count = 1;
        return 1;
    }
    usb_stream_poll();
    if (!allowed || !context || !context->send_data || !usb_stream_ready())
    {
        usb_stream_release();
        return 0;
    }
    if (page == (USB_STREAM_PAGE | 1))
    {
        if (usb_stream_active()) return 0;
        usb_stream.allocation = fio_malloc(USB_STREAM_BYTES + 63u);
        if (!usb_stream.allocation) return 0;
        usb_stream.last_ms = get_ms_clock();
        response->param[0] = page;
        response->param[1] = USB_STREAM_ABI;
        response->param[2] = USB_STREAM_GEOM;
        response->param[3] = 25;
        response->param[4] = USB_STREAM_BYTES;
        response->param_count = 5;
        return 1;
    }
    if (page != (USB_STREAM_PAGE | 2) || !usb_stream_active()) return 0;
    if (usb_stream_frame(context, response)) return 1;
    usb_stream_release();
    response->param_count = 0;
    return 0;
}

#endif
