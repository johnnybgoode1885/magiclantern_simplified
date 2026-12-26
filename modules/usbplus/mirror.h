/* Single DryOS recorder task produces complete MLV blocks. Only the combined
 * USB handler consumes. Only a USB-only writer may wait for space. A failed mirror
 * cannot change the result returned by the primary card writer. */
#include "usb_only.h"
#define MIRROR_BASE 0x4c4a5000u
#define MIRROR_CAP (6u << 20)
enum { MIRROR_OFF, MIRROR_ARMED, MIRROR_LIVE, MIRROR_DONE, MIRROR_FAILED, MIRROR_CLOSING };
static volatile int mirror_recorder_present;
static struct {
    volatile unsigned state, head, tail, copying, last_ms, fault;
    volatile unsigned exclusive, producer, drain;
    unsigned count;
    struct { void *allocation; uint8_t *base; unsigned used; } areas[3];
    struct { uint8_t *bytes; unsigned size, hash, area, mask; } slots[8];
} mirror;

static int usb_mirror_active(void) { return mirror.state != MIRROR_OFF; }

/* Called only with the USB transaction lock held. A disconnect during DMA
 * defers reclamation until a subsequent tick observes the producer exit. */
static void usb_mirror_close(void)
{
    unsigned irq = cli();
    if (mirror.state) mirror.state = MIRROR_CLOSING;
    int busy = mirror.copying || mirror.producer;
    sei(irq);
    if (busy) return;
    for (unsigned i = 0; i < mirror.count; ++i) fio_free(mirror.areas[i].allocation);
    if (mirror.exclusive) usb_only_unlock();
    memset(&mirror, 0, sizeof(mirror));
}

/* Has the host stopped asking? The recorder calls this while the USB task sets
 * last_ms. Read last_ms first, and compare signed: with the clock read first, a
 * poll in between made the time -1, which ended takes at random. */
static int usb_mirror_late(void)
{
    unsigned last = mirror.last_ms;
    return (int32_t)(get_ms_clock() - last) > 3000;
}

static void usb_mirror_poll(void)
{
    if (mirror.state && (mirror.state == MIRROR_CLOSING || usb_mirror_late())) usb_mirror_close();
}

static unsigned mirror_hash(const uint8_t *data, unsigned size)
{
    unsigned hash = 2166136261u;
    for (unsigned i = 0; i < size; i += 65536u) hash = (hash ^ data[i]) * 16777619u;
    return (hash ^ data[size-1]) * 16777619u;
}

/* Linked by the opt-in mlv_lite variant only. Events 1 header, 2 VIDF,
 * 3 AUDF, 4 end, 5 recorder failure. All source ranges are recorder-owned. */
static void mirror_push(unsigned event, const void *source, unsigned size, unsigned gap)
{
    if (!event) { mirror_recorder_present = 1; return; }
    if (!mirror.state) return;
    unsigned irq = cli();
    if ((event == 1 ? mirror.state != MIRROR_ARMED : mirror.state != MIRROR_LIVE) ||
        mirror.copying)
    {
        sei(irq);
        return;
    }
    if (event == 4 || event == 5)
    {
        mirror.fault = event == 5 ? 4 : 0;
        mirror.state = event == 4 ? MIRROR_DONE : MIRROR_FAILED;
        sei(irq);
        return;
    }
    if (!source || size < 16 || size > MIRROR_CAP || event > 3 ||
        (event == 2 && (size < 32 || gap > size - 32)) || (event != 2 && gap))
    {
        mirror.fault = 2;
        mirror.state = MIRROR_FAILED;
        sei(irq);
        return;
    }
    /* Pack two normal frames per allocation. Larger blocks reserve both
     * halves. Six frames is the primary writer's maximum batch size. */
    unsigned area, mask = 0;
    for (area = 0; area < mirror.count; ++area)
    {
        unsigned used = mirror.areas[area].used;
        if (size <= MIRROR_CAP / 2 && used != 3) mask = used & 1 ? 2 : 1;
        else if (!used) mask = 3;
        if (mask) break;
    }
    if (!mask)
    {
        mirror.fault = 1;
        mirror.state = MIRROR_FAILED;
        sei(irq);
        return;
    }
    unsigned index = mirror.head & 7;
    mirror.areas[area].used |= mask;
    mirror.slots[index].area = area;
    mirror.slots[index].mask = mask;
    mirror.slots[index].bytes = mirror.areas[area].base +
                                (mask == 2 ? MIRROR_CAP / 2 + 64 : 0);
    mirror.copying = 1;
    sei(irq);
    uint8_t *dst = mirror.slots[index].bytes;
    int ok = 1;
    if (event == 2)
    {
        int channel = -1;
        ok = !hpcopy_reserve(&channel);
        if (ok)
        {
            int rc = xdmac_copy_sync(channel, dst, (void *)source, size);
            ok = !hpcopy_release(channel) && !rc;
        }
        if (ok && gap) memset(dst + 32, 0, gap);
    }
    else memcpy(dst, source, size);
    if (ok)
    {
        dst[size] = 0;
        mirror.slots[index].size = size;
        mirror.slots[index].hash = mirror_hash(dst, size);
    }
    irq = cli();
    if (mirror.state != MIRROR_CLOSING)
    {
        if (ok) { mirror.head++; mirror.state = MIRROR_LIVE; }
        else { mirror.fault = 3; mirror.state = MIRROR_FAILED; }
    }
    mirror.copying = 0;
    sei(irq);
}

void usbplus_lj_v1(unsigned event, const void *source, unsigned size, unsigned gap)
{
    if (!mirror.exclusive) mirror_push(event, source, size, gap);
}

/* A disconnect sets CLOSING. The recorder sees it even if no more frames
 * arrive. No queue storage or guard is released until the final callback. */
static int usb_only_publish(unsigned event, const void *block, unsigned bytes, unsigned gap)
{
    if (!mirror.exclusive || !mirror.producer) return 0;
    if (event == 4 || event == 5)
    {
        /* A failure before the first header also needs a terminal response. */
        unsigned irq = cli();
        if (mirror.state == MIRROR_ARMED || mirror.state == MIRROR_LIVE)
        {
            /* The recorder's reason bits go above the fault number. */
            mirror.fault = event == 4 && mirror.state == MIRROR_LIVE ? 0 : 4 | (bytes & 0xffffu) << 8;
            mirror.state = mirror.fault ? MIRROR_FAILED : MIRROR_DONE;
        }
        mirror.producer = 0;
        sei(irq);
        return 1;
    }
    if (usb_mirror_late()) return 0;
    if (!event) return !mirror.drain &&
        (mirror.state == MIRROR_ARMED || mirror.state == MIRROR_LIVE);
    if (mirror.state != (event == 1 ? MIRROR_ARMED : MIRROR_LIVE)) return 0;
    /* Let the SRM queue absorb brief host stalls, including an audio
     * block arriving in the middle of a burst. Never wait inside cli. */
    for (unsigned retry = 0; retry < 50 && bytes <= MIRROR_CAP; ++retry)
    {
        unsigned irq = cli();
        int available = 0;
        for (unsigned i = 0; i < mirror.count; ++i)
        {
            unsigned used = mirror.areas[i].used;
            if (!used || (used != 3 && bytes <= MIRROR_CAP / 2)) available = 1;
        }
        sei(irq);
        if (available || mirror.state == MIRROR_CLOSING) break;
        msleep(5);
    }
    unsigned before = mirror.head;
    mirror_push(event, block, bytes, gap);
    return mirror.state == MIRROR_LIVE && mirror.head == before + 1;
}

static int mirror_request(struct ptp_context *ctx, unsigned page, struct ptp_msg *r, int ready)
{
    if (page == MIRROR_BASE)
    {
        usb_mirror_close();
        r->param_count = 1;
        r->param[0] = page;
        return 1;
    }
    usb_mirror_poll();
    if (!ready) return 0;
    if (page == MIRROR_BASE + 4)
    {
        if (!mirror.exclusive || !mirror.producer || mirror.drain) return 0;
        mirror.drain = 1;
        r->param_count = 1;
        r->param[0] = page;
        return 1;
    }
    if (page == MIRROR_BASE + 1 || page == MIRROR_BASE + 3)
    {
        int only = page == MIRROR_BASE + 3;
        if (mirror.state || (!only && !mirror_recorder_present)) return 0;
        if (only)
        {
            if (!usb_only_lock()) return 0;
            mirror.exclusive = 1;
        }
        for (unsigned i = 0; i < 3; ++i)
        {
            void *buf = fio_malloc(MIRROR_CAP + 128u);
            if (!buf) break;
            mirror.areas[i].allocation = buf;
            mirror.areas[i].base = UNCACHEABLE((void *)(((uintptr_t)buf + 63u) & ~(uintptr_t)63u));
            mirror.count++;
        }
        if (mirror.count < 2) { usb_mirror_close(); return 0; }
        mirror.last_ms = get_ms_clock();
        mirror.state = MIRROR_ARMED;
        if (only)
        {
            struct usb_only_request request = {USB_ONLY_ABI, 0, usb_only_publish};
            mirror.producer = 1;
            ml_notify_cbr(USB_ONLY_EVENT, &request);
            if (!request.accepted)
            {
                mirror.producer = 0;
                usb_mirror_close();
                return 0;
            }
            r->param[3] = USB_ONLY_ABI;
        }
        r->param[0] = page;
        r->param[1] = mirror.count;
        r->param[2] = MIRROR_CAP;
        r->param_count = only ? 4 : 3;
        return 1;
    }
    if (page != MIRROR_BASE + 2 || !mirror.state || mirror.state == MIRROR_CLOSING) return 0;
    unsigned irq = cli();
    unsigned state = mirror.state, head = mirror.head, tail = mirror.tail, fault = mirror.fault;
    sei(irq);
    r->param[0] = page;
    r->param[1] = state;
    r->param[2] = tail;
    r->param[3] = 0;
    r->param[4] = fault;
    if (head != tail && !fault)
    {
        unsigned i = tail & 7;
        unsigned size = mirror.slots[i].size;
        /* End on a short packet even if container size was packet aligned. */
        unsigned wire = size + (((size + 12u) & 511u) == 0);
        if (!usb_send_buffer(ctx, mirror.slots[i].bytes, wire))
        {
            usb_mirror_close();
            return 0;
        }
        r->param[3] = size;
        r->param[4] = mirror.slots[i].hash;
        irq = cli();
        mirror.areas[mirror.slots[i].area].used &= ~mirror.slots[i].mask;
        mirror.tail = tail + 1;
        sei(irq);
    }
    r->param_count = 5;
    mirror.last_ms = get_ms_clock();
    return 1;
}
