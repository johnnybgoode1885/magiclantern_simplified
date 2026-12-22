#ifndef RAWUSB_RAWPROBE_H
#define RAWUSB_RAWPROBE_H

#define RAWUSB_RAW_PROGRESS 0x52415724
#define RAWUSB_PROBE_ABI 1
#define RAWUSB_PROBE_PIN_ABI 2
#define RAWUSB_PROBE_POLL_ABI 3

extern int raw_lv_is_enabled(void);
extern void *lv_raw_get_buffer(void);
extern int lv_raw_get_width(void), lv_raw_get_height(void), lv_raw_get_bits_per_pixel(void);
extern unsigned int raw_5d4_write_completions(void);

static int rawprobe_fingerprint(uintptr_t address, unsigned int width, unsigned int height,
                                unsigned int bpp, uint32_t shadow_address, uint32_t geometry,
                                uint32_t state, unsigned int write, uint32_t *fingerprint)
{
    if (address < 0x40004000 || address > 0x5effffff || (address & 3) ||
        width != 4248 || height != 2214 || bpp != 14 ||
        (shadow_address & 0x3fffffff) != (address & 0x3fffffff) ||
        geometry != 0x08a41d0a || (state & 8))
        return 0;
    const volatile uint32_t *pixels = (const volatile uint32_t *)address;
    uint32_t hash = 2166136261u;
    /* Sample three separated regions with aligned reads through the DMA alias. */
    for (unsigned int region = 0; region < 3; region++)
        for (unsigned int word = 0; word < 16; word++)
            hash = (hash ^ pixels[0x40000 + region * 0x100000 + word]) * 16777619u;
    if (!(*(const volatile uint32_t *)0xd0026400 & 8) &&
        write == raw_5d4_write_completions())
    {
        *fingerprint = hash;
        return 1;
    }
    return 0;
}

static void rawprobe_measure(uint32_t result[4])
{
    unsigned int start = raw_5d4_write_completions();
    unsigned int observed = start;
    uint32_t previous_hash = 0;
    unsigned int valid = 0, changed = 0;
    uint32_t started_ms = get_ms_clock();
    while (lv && is_movie_mode() && raw_lv_is_enabled() && !RECORDING &&
           (uint32_t)get_ms_clock() - started_ms < 2000)
    {
        unsigned int write = raw_5d4_write_completions();
        if (write != observed)
        {
            uint32_t hash;
            if (rawprobe_fingerprint((uintptr_t)lv_raw_get_buffer(), lv_raw_get_width(),
                                     lv_raw_get_height(), lv_raw_get_bits_per_pixel(),
                                     shamem_read(0xd0026408), shamem_read(0xd0026410),
                                     *(const volatile uint32_t *)0xd0026400, write, &hash))
            {
                observed = write;
                changed += valid && previous_hash != hash;
                previous_hash = hash;
                valid++;
            }
        }
        msleep(10);
    }
    result[0] = (uint32_t)get_ms_clock() - started_ms;
    result[1] = raw_5d4_write_completions() - start;
    result[2] = valid;
    result[3] = changed;
}

#endif
