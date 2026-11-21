#include "dryos.h"
#include "propvalues.h"
#include "shoot.h"
#include "timer.h"
#include "mem.h"
#include "raw.h"
#ifdef RAWPROBE_REDIRECT
#include "fio-ml.h"
#endif
#include "../rawusb/rawprobe.h"

#ifdef RAWPROBE_AUTO_CLIP
#include "debug.h"
#include "gui-common.h"
#include "menu.h"

/* 5D4.133 platform/gui.h maps the Movie START/STOP button to 0x1e. */
enum { RECORD_BUTTON_5D4 = 0x1e };
static int auto_clip_used;
#endif

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

/* fe3b55fe stores ten 0x44-byte requests in the encoder state.
 * fe3b56ac increments the request sequence after dispatch. */
static const volatile uint32_t *encoder_sequence(uintptr_t address)
{
    uintptr_t physical = (uintptr_t)CACHEABLE(address);
    if (physical < 0x4000 || physical > 0x1ffff13c || (physical & 3))
        return NULL;
    return (const volatile uint32_t *)(address + 0xec0);
}

/* The Bayer path publishes this block after mailbox submission.
 * Canon's dump labels +0x104 pWrRawAddress and +0x110 pMem1WrAddress. */
static int bayer_destinations(uint32_t *pepper, uint32_t *mem1)
{
    const volatile uint32_t *published = (const volatile uint32_t *)0x18c30;
    uintptr_t address = *published;
    uintptr_t physical = (uintptr_t)CACHEABLE(address);
    if (physical < 0x4000 || physical > 0x1ffffeec || (physical & 3))
        return 0;

    const volatile uint32_t *frame = UNCACHEABLE((void *)physical);
    *pepper = frame[0x104 / 4];
    *mem1 = frame[0x110 / 4];
    return address == *published &&
           *pepper == frame[0x104 / 4] && *mem1 == frame[0x110 / 4];
}

enum
{
    PEPPER_DMA = 0xd0058000u,
    PEPPER_PITCH = 6156,
    PEPPER_ROWS = 2166, /* Canon programs height - 1 in the reader. */
};

static const uint32_t pepper_addresses[] = {0x43b50000, 0x761a8000};

enum { PEPPER_EXPORT_FRAMES = 4, PEPPER_PATCH_WORDS = 12 };
/* Byte offsets are aligned to a four-pixel group and a 32-bit read. */
static const uint16_t pepper_patch_rows[] = {0, 0, 96, 96, 1080, 2164, 2164};
static const uint16_t pepper_patch_x[] = {0, 6132, 0, 6132, 3060, 0, 6132};
enum { PEPPER_EXPORT_WORDS = 3 + COUNT(pepper_patch_rows) * PEPPER_PATCH_WORDS };
/* Each record contains the slot address, switch sequence and seven two-row patches. */
static uint32_t pepper_export[PEPPER_EXPORT_FRAMES][PEPPER_EXPORT_WORDS];
static unsigned int export_frames, export_word, export_ready;

/* Register addresses from PepperPack.c and PepperUnpack.c in 1.3.3.
 * Read Canon's register shadow, the same mechanism used for EDMAC. */
static const uint32_t pepper_registers[] = {
    0xd0008094, 0xd0008264, 0xd0008268, 0xd0008bf0,
    0xd0008124, 0xd000827c, 0xd0008c58,
    0xd003724c, 0xd0037254, 0xd0037258, 0xd0037264,
    0xd0008064, 0xd0008074, 0xd0008084, 0xd00371fc, 0xd0037224,
    0xd0008068, 0xd0008078, 0xd0008088, 0xd0037200, 0xd0037228,
};
/* Register shadow values followed by the YUV descriptor's Pepper addresses
 * (input and output), and two masks of EDMAC shadows matching either slot. */
static uint32_t pepper_route[COUNT(pepper_registers) + 4];

static void capture_pepper_route(void)
{
    for (unsigned int i = 0; i < COUNT(pepper_registers); i++)
        pepper_route[i] = shamem_read(pepper_registers[i]);

    const volatile uint32_t *published = (const volatile uint32_t *)0x18c4c;
    uintptr_t address = *published;
    uintptr_t physical = address & 0x3fffffff;
    unsigned int route = COUNT(pepper_registers);
    pepper_route[route] = 0;
    pepper_route[route + 1] = 0;
    if (physical >= 0x4000 && physical <= 0x1ffffeec && !(physical & 3))
    {
        const volatile uint32_t *frame = UNCACHEABLE((void *)physical);
        uint32_t input = frame[0x10c / 4];
        uint32_t output = frame[0x104 / 4];
        if (address == *published && input == frame[0x10c / 4] && output == frame[0x104 / 4])
        {
            pepper_route[route] = input;
            pepper_route[route + 1] = output;
        }
    }

    const uint32_t (*channels)[2] = (const void *)0xfeb82484;
    pepper_route[route + 2] = pepper_route[route + 3] = 0;
    for (unsigned int i = 0; i < 50; i++)
    {
        uint32_t shadow = shamem_read(channels[i][0] + 8) & 0x3fffffff;
        if (shadow == (pepper_addresses[0] & 0x3fffffff) ||
            shadow == (pepper_addresses[1] & 0x3fffffff))
            pepper_route[route + 2 + i / 32] |= 1u << (i % 32);
    }
}

/* Canon publishes the Bayer and YUV setup pointers at 0x18c20 and
 * 0x18c3c. The first word points to LV_PEPPER_DRIVER_PARAM_T. */
static int pepper_ram_valid(uintptr_t address, unsigned int bytes)
{
    return address >= 0x4000 && address <= 0x20000000 - bytes && !(address & 3);
}

static void capture_pepper_setup(uint32_t result[4], uintptr_t publication,
                                 uint32_t *pack)
{
    const volatile uint32_t *published = (const volatile uint32_t *)publication;
    uint32_t setup_address = *published;
    uintptr_t setup_base = (uintptr_t)CACHEABLE(setup_address);
    if (!pepper_ram_valid(setup_base, 4))
        return;
    const volatile uint32_t *setup = UNCACHEABLE((void *)setup_base);
    uint32_t pepper_address = *setup;
    uintptr_t pepper_base = (uintptr_t)CACHEABLE(pepper_address);
    if (!pepper_ram_valid(pepper_base, 28))
        return;
    const volatile uint32_t *pepper = UNCACHEABLE((void *)pepper_base);
    uint32_t write_channel = pepper[3], read_channel = pepper[4];
    uint32_t routes_address = pepper[5], routes_count = pepper[6];
    uintptr_t routes_base = (uintptr_t)CACHEABLE(routes_address);
    uint32_t endpoint_blocks = 0;
    uint32_t pack_fields[3] = {0};
    int have_pack = pack && pepper_ram_valid(pepper_base, 0x318);
    if (routes_count <= 64 && pepper_ram_valid(routes_base, routes_count * 8))
    {
        const volatile uint32_t (*routes)[2] = UNCACHEABLE((void *)routes_base);
        for (unsigned int i = 0; i < routes_count; i++)
            if (routes[i][1] == 62 && routes[i][0] < 32)
                endpoint_blocks |= 1u << routes[i][0];
    }

    if (have_pack)
        for (unsigned int i = 0; i < COUNT(pack_fields); i++)
            pack_fields[i] = pepper[0x30c / 4 + i];

    if (*published != setup_address || *setup != pepper_address ||
        pepper[3] != write_channel || pepper[4] != read_channel ||
        pepper[5] != routes_address || pepper[6] != routes_count)
        return;
    result[0] = 1;
    result[1] = write_channel;
    result[2] = read_channel;
    result[3] = endpoint_blocks;
    if (have_pack)
    {
        pack[0] = 1;
        for (unsigned int i = 0; i < COUNT(pack_fields); i++)
            pack[i + 1] = pack_fields[i];
    }
}

enum { PEPPER_TRACE_ROWS = 40, PEPPER_TRACE_WORDS = 20 };
enum { PEPPER_MULTI_OFFSET = 39 + PEPPER_TRACE_ROWS * PEPPER_TRACE_WORDS };
enum { PEPPER_WRITER_OFFSET = PEPPER_MULTI_OFFSET + 19 };
#ifdef RAWPROBE_WRITER_HOOK
extern int raw_5d4_writer_trace_start(void);
extern unsigned int raw_5d4_writer_trace_stop(uint32_t (*output)[2], unsigned int capacity);
enum { PEPPER_WRITER_TRACE_ROWS = 64 };
static uint32_t pepper_writer_trace[PEPPER_WRITER_TRACE_ROWS][2];
enum { PEPPER_READER_COMPLETION_OFFSET = PEPPER_WRITER_OFFSET + 2 + PEPPER_WRITER_TRACE_ROWS * 2 };
#ifdef RAWPROBE_READER_HOOK
extern int raw_5d4_reader_trace_start(void);
extern unsigned int raw_5d4_reader_trace_stop(uint32_t (*output)[5], unsigned int capacity);
static uint32_t pepper_reader_trace[64][5];
enum { PEPPER_READER_START_OFFSET = PEPPER_READER_COMPLETION_OFFSET + 2 + 64 * 5 };
#ifdef RAWPROBE_READER_START_HOOK
extern int raw_5d4_reader_start_trace_start(void);
extern unsigned int raw_5d4_reader_start_trace_stop(uint32_t (*output)[2], unsigned int capacity);
static uint32_t pepper_reader_start_trace[64][2];
enum { PEPPER_REDIRECT_OFFSET = PEPPER_READER_START_OFFSET + 2 + 64 * 2 };
#ifdef RAWPROBE_REDIRECT
#ifndef RAWPROBE_AUTO_CLIP
#error RAWPROBE_REDIRECT requires automatic recording stop
#endif
extern int raw_5d4_redirect_reserve_slot(int active);
extern int raw_5d4_redirect_arm(void);
extern void raw_5d4_redirect_finish_pair(uint32_t result[12]);
static uint32_t pepper_setup_export[PEPPER_REDIRECT_OFFSET + 13];
#else
static uint32_t pepper_setup_export[PEPPER_REDIRECT_OFFSET];
#endif
#else
static uint32_t pepper_setup_export[PEPPER_READER_START_OFFSET];
#endif
#else
static uint32_t pepper_setup_export[PEPPER_READER_COMPLETION_OFFSET];
#endif
#else
static uint32_t pepper_setup_export[PEPPER_WRITER_OFFSET];
#endif

static void capture_direct_ss_setup(uint32_t result[10])
{
    /* DirectSSCaptureDriverSub reads the flags at base +0x20. Its
     * update routine derives the CFA phase from the input phase and
     * horizontal and vertical offsets in the configuration block. */
    const volatile uint32_t *flags = (const volatile uint32_t *)0x01ac2e7c;
    const volatile uint32_t *config = (const volatile uint32_t *)0x01ad5f74;
    result[0] = flags[0x20 / 4];
    result[1] = config[0x08 / 4];
    result[2] = config[0x0c / 4];
    result[3] = config[0x38 / 4];
    result[4] = config[0x48 / 4];
    result[5] = config[0x3c / 4];
    result[6] = config[0x40 / 4];
    result[7] = shamem_read(0xd00429d4);
    result[8] = shamem_read(0xd00429d8);
    result[9] = shamem_read(0xd0037028);
}

struct pepper_probe
{
    uint32_t active_address;
    uint32_t furthest_offset;
    uint32_t hashes[2];
    unsigned int switches[2];
    unsigned int progressed_switches[2];
    unsigned int valid[2];
    unsigned int changed[2];
    uint32_t max_write_offset[2];
    unsigned int tail_samples[2];
    unsigned int tail_poll_windows;
    uint32_t completed_at[2];
    uint32_t last_writer_poll;
    unsigned int completed_mask;
    uint32_t reuse_lower_us[2];
    uint32_t reuse_upper_us[2];
};

struct pepper_reader
{
    uint32_t channel_code;
    uint32_t geometry;
    uint32_t endpoints[5];
    uint32_t advancing_polls;
    uint32_t slot_polls[2];
    uint32_t slot_switches;
    uint32_t writer_same_slot_polls;
    uint32_t max_offset[2];
    uint32_t last_slot;
    uint32_t state_bits;
    uint32_t live_changes;
    uint32_t previous_live;
    uint32_t selector_control;
    uint32_t reader_ahead_polls;
};

enum { PEPPER_READER_WORDS = 18 };
static uint32_t pepper_reader_export[PEPPER_READER_WORDS];

static uint32_t pepper_active_address(uint32_t live)
{
    for (unsigned int slot = 0; slot < COUNT(pepper_addresses); slot++)
    {
        uint32_t base = pepper_addresses[slot] & 0x3fffffff;
        if (live >= base && live - base < PEPPER_ROWS * PEPPER_PITCH)
            return pepper_addresses[slot];
    }
    return 0;
}

/* Trace MOV4K60P_StartPath's main-core bundle without altering it. */
static void sample_multi_producer(uint32_t result[4])
{
    const volatile uint32_t *stage_root = (const volatile uint32_t *)0x7bc8;
    const volatile uint32_t *path_flag = (const volatile uint32_t *)0xb7b0;
    uint32_t stage_address = *stage_root;
    uintptr_t stage_base = (uintptr_t)CACHEABLE(stage_address);
    if (!pepper_ram_valid(stage_base, 0x24))
        return;
    const volatile uint32_t *stage = UNCACHEABLE((void *)stage_base);
    uint32_t controller_address = stage[0x14 / 4];
    uintptr_t controller_base = (uintptr_t)CACHEABLE(controller_address);
    if (!pepper_ram_valid(controller_base, 0x30))
        return;
    const volatile uint32_t *controller = UNCACHEABLE((void *)controller_base);
    /* Controller methods compare the vtable against 0xfedd9f48's first word. */
    if (controller[0] != *(const uint32_t *)0xfedd9f48)
        return;
    uint32_t op = *path_flag ? 2 : 3;
    unsigned int bundle_index = op == 2 ? 0x28 / 4 : 0x2c / 4;
    uint32_t bundle_address = controller[bundle_index];
    uintptr_t bundle_base = (uintptr_t)CACHEABLE(bundle_address);
    if (!pepper_ram_valid(bundle_base, 4))
        return;

    uint32_t source = stage[0x20 / 4];
    uint32_t request_address = 0, reader_base = 0;
    {
        const volatile uint32_t *bundle = UNCACHEABLE((void *)bundle_base);
        request_address = *bundle;
        uintptr_t request_base = (uintptr_t)CACHEABLE(request_address);
        if (!pepper_ram_valid(request_base, 8))
            return;
        const volatile uint32_t *request = UNCACHEABLE((void *)request_base);
        reader_base = request[1];
        if (*bundle != request_address || request[1] != reader_base)
            return;
    }
    if (*stage_root != stage_address || stage[0x14 / 4] != controller_address ||
        controller[bundle_index] != bundle_address || (*path_flag ? 2u : 3u) != op ||
        stage[0x20 / 4] != source)
        return;

    result[0] = op;
    result[1] = source;
    result[2] = request_address;
    result[3] = reader_base;
}

/* Pair the published Bayer fields with both channels in the same poll.
 * This timestamps observations of changes, not mailbox submissions. */
static void sample_pepper_addresses(void)
{
    uint32_t count = pepper_setup_export[38];
    if (count == PEPPER_TRACE_ROWS)
        return;

    const volatile uint32_t *published = (const volatile uint32_t *)0x18c30;
    const volatile uint32_t *writer = (const volatile uint32_t *)PEPPER_DMA;
    const volatile uint32_t *reader = (const volatile uint32_t *)0xd0058c00;
    /* The engine stores this pair when registering channel 41's callback. */
    const volatile uint32_t *callback = UNCACHEABLE((void *)0x01ad00c4);
    uint32_t address = *published;
    uintptr_t base = (uintptr_t)CACHEABLE(address);
    if (!pepper_ram_valid(base, 0x110))
        return;
    const volatile uint32_t *frame = UNCACHEABLE((void *)base);
    uint32_t row[PEPPER_TRACE_WORDS] = {
        (uint32_t)get_us_clock(), frame[0x104 / 4], frame[0x108 / 4],
        frame[0x10c / 4], shamem_read(PEPPER_DMA + 8), shamem_read(0xd0058c08),
        writer[2], reader[2], callback[0], callback[1], reader[0], reader[0x30 / 4], 0,
    };
    /* Retain end-of-buffer observations even when the staged base is unchanged. */
    uint32_t reader_base = row[5] & 0x3fffffff;
    if (reader_base == (pepper_addresses[0] & 0x3fffffff) ||
        reader_base == (pepper_addresses[1] & 0x3fffffff))
        row[12] = (row[7] & 0x3fffffff) == reader_base + PEPPER_ROWS * PEPPER_PITCH;
    sample_multi_producer(&row[13]);
    /* fe13fe80 dispatches the Bayer update through RAM's active table. */
    const volatile uint32_t *table_root = (const volatile uint32_t *)0x842c;
    row[17] = *table_root;
    if (row[17] == 0xfede36e4 || row[17] == 0xfede372c)
        row[18] = *(const uint32_t *)(row[17] + 0x30);
    row[19] = *(const volatile uint32_t *)0x13620;
    if (*table_root != row[17])
        return;
    if (*published != address || frame[0x104 / 4] != row[1] ||
        frame[0x108 / 4] != row[2] || frame[0x10c / 4] != row[3] ||
        shamem_read(PEPPER_DMA + 8) != row[4] || shamem_read(0xd0058c08) != row[5])
        return;

    uint32_t *output = &pepper_setup_export[39 + count * PEPPER_TRACE_WORDS];
    if (count)
    {
        const uint32_t *previous = output - PEPPER_TRACE_WORDS;
        if (!memcmp(previous + 1, row + 1, 5 * sizeof(uint32_t)) &&
            !memcmp(previous + 8, row + 8, (PEPPER_TRACE_WORDS - 8) * sizeof(uint32_t)))
            return;
    }
    memcpy(output, row, sizeof(row));
    pepper_setup_export[38]++;

    if (row[8] == 0x01c5f96b && row[9] == 1 && !pepper_setup_export[PEPPER_MULTI_OFFSET])
    {
        uint32_t *multi = &pepper_setup_export[PEPPER_MULTI_OFFSET];
        const volatile uint32_t *state = UNCACHEABLE((void *)0x01ac33ec);
        const volatile uint32_t *config = UNCACHEABLE((void *)0x01ad6624);
        const volatile uint16_t *code = UNCACHEABLE((void *)0x01c5f96a);
        multi[1] = state[0x10 / 4];
        multi[2] = config[0x0c / 4];
        /* Thumb entry is halfword-aligned. Export the exact first 64 bytes. */
        for (unsigned int i = 0; i < 16; i++)
            multi[3 + i] = code[2 * i] | ((uint32_t)code[2 * i + 1] << 16);
        multi[0] = 1;
    }
}

static void sample_pepper_reader(struct pepper_reader *reader)
{
    const volatile uint32_t *read_dma = (const volatile uint32_t *)0xd0058c00;
    const volatile uint32_t *write_dma = (const volatile uint32_t *)PEPPER_DMA;
    uint32_t live = read_dma[2] & 0x3fffffff;
    uint32_t previous = reader->previous_live;
    reader->state_bits |= read_dma[0];
    reader->live_changes += live != previous;
    reader->previous_live = live;

    uint32_t address = pepper_active_address(live);
    /* A forward step within a slot distinguishes transfer progress from a
     * programmed address change, without relying on the channel state bits. */
    if (!address || live <= previous || pepper_active_address(previous) != address)
        return;

    reader->advancing_polls++;
    unsigned int slot = address == pepper_addresses[1];
    reader->slot_polls[slot]++;
    reader->max_offset[slot] = MAX(reader->max_offset[slot],
                                  live - (address & 0x3fffffff));
    reader->slot_switches += reader->last_slot && reader->last_slot != address;
    reader->last_slot = address;

    uint32_t write_live = write_dma[2] & 0x3fffffff;
    if ((write_dma[0] & 8) && pepper_active_address(write_live) == address)
    {
        reader->writer_same_slot_polls++;
        reader->reader_ahead_polls += live > write_live;
    }
}

static void capture_pepper_reader_route(struct pepper_reader *reader)
{
    reader->previous_live = *(const volatile uint32_t *)0xd0058c08 & 0x3fffffff;
    reader->geometry = shamem_read(0xd0058c10);
    reader->selector_control = shamem_read(0xd0005514);
    /* Canon's connect-read routine uses this channel code and selector table. */
    reader->channel_code = *(const volatile uint32_t *)(0x9e7c + 4 * 41);
    const uint32_t (*endpoints)[3] = (const void *)0xfeb82960;
    for (unsigned int i = 0; i < 134; i++)
        if (shamem_read(0xd0005000 + endpoints[i][0]) == reader->channel_code)
            reader->endpoints[i / 32] |= 1u << (i % 32);
}

/* Sleep-based polling missed the end of the writer's active window.
 * Briefly poll near the tail, with a per-run limit on busy polling. */
static uint32_t sample_pepper_tail(const volatile uint32_t *dma,
                                   uint32_t address, uint32_t offset)
{
    uint32_t base = address & 0x3fffffff;
    uint32_t start = (uint32_t)get_us_clock();
    do
    {
        uint32_t live = dma[2] & 0x3fffffff;
        if (live < base || live - base > PEPPER_ROWS * PEPPER_PITCH)
            break;
        offset = MAX(offset, live - base);
        if (!(dma[0] & 8))
            break;
    } while ((uint32_t)get_us_clock() - start < 7000);
    return offset;
}

static void sample_pepper(struct pepper_probe *probe)
{
    const volatile uint32_t *dma = (const volatile uint32_t *)PEPPER_DMA;
    if (!(dma[0] & 8) || shamem_read(PEPPER_DMA + 0x10) != 0x0875180c)
        return;

    uint32_t live = dma[2] & 0x3fffffff;
    uint32_t address = pepper_active_address(live);
    if (!address || !(dma[0] & 8))
        return;

    uint32_t offset = live - (address & 0x3fffffff);
    unsigned int current_slot = address == pepper_addresses[1];
    uint32_t now = (uint32_t)get_us_clock();
    if (probe->active_address != address && (probe->completed_mask & (1u << current_slot)))
    {
        probe->reuse_lower_us[current_slot] = probe->last_writer_poll - probe->completed_at[current_slot];
        probe->reuse_upper_us[current_slot] = now - probe->completed_at[current_slot];
        probe->completed_mask &= ~(1u << current_slot);
    }
    probe->last_writer_poll = now;
    if (offset >= 1550 * PEPPER_PITCH && !probe->tail_samples[current_slot] &&
        probe->tail_poll_windows < 6)
    {
        probe->tail_poll_windows++;
        offset = sample_pepper_tail(dma, address, offset);
        if (offset == PEPPER_ROWS * PEPPER_PITCH && !probe->reuse_upper_us[current_slot])
        {
            probe->completed_at[current_slot] = (uint32_t)get_us_clock();
            probe->completed_mask |= 1u << current_slot;
        }
    }
    probe->max_write_offset[current_slot] = MAX(probe->max_write_offset[current_slot], offset);
    if (probe->active_address == address)
    {
        probe->furthest_offset = MAX(probe->furthest_offset, offset);
        return;
    }

    uint32_t previous = probe->active_address;
    uint32_t progress = probe->furthest_offset;
    probe->active_address = address;
    probe->furthest_offset = offset;
    if (!previous)
        return;

    unsigned int slot = previous == pepper_addresses[1];
    probe->switches[slot]++;
    if (progress < 100 * PEPPER_PITCH)
        return;
    probe->progressed_switches[slot]++;

    /* Read the previous slot while the live pointer is in the other slot. */
    const volatile uint32_t *pixels = (const volatile uint32_t *)previous;
    uint32_t hash = 2166136261u;
    uint32_t *record = (export_frames < PEPPER_EXPORT_FRAMES &&
                        progress >= 2164 * PEPPER_PITCH + 6132) ?
                       pepper_export[export_frames] : NULL;
    for (unsigned int row = 0; row < 4; row++)
        for (unsigned int word = 0; word < 6; word++)
        {
            uint32_t value = pixels[(96 + row) * (PEPPER_PITCH / 4) + 256 + word];
            hash = (hash ^ value) * 16777619u;
        }

    /* Bottom rows require positive evidence that DMA reached them. Keep
     * zeroed patch entries for transfers whose progress was sampled earlier. */
    if (record)
        for (unsigned int patch = 0; patch < COUNT(pepper_patch_rows); patch++)
        {
            unsigned int row = pepper_patch_rows[patch];
            unsigned int x = pepper_patch_x[patch];
            for (unsigned int line = 0; line < 2; line++)
                for (unsigned int word = 0; word < 6; word++)
                {
                    unsigned int offset = (row + line) * PEPPER_PITCH + x + word * 4;
                    uint32_t value = progress >= offset + 4 ? pixels[offset / 4] : 0;
                    record[3 + patch * PEPPER_PATCH_WORDS + line * 6 + word] = value;
                }
        }

    uint32_t after = dma[2] & 0x3fffffff;
    if (!(dma[0] & 8) || after < live || pepper_active_address(after) != address)
        return;
    probe->changed[slot] += probe->valid[slot] && probe->hashes[slot] != hash;
    probe->hashes[slot] = hash;
    probe->valid[slot]++;
    if (record)
    {
        record[0] = previous;
        record[1] = probe->switches[0] + probe->switches[1];
        record[2] = progress;
        probe->tail_samples[slot]++;
        export_frames++;
    }
}

static uint32_t canon_recording_state(void)
{
    return __recording;
}

enum probe_failure
{
    PROBE_STANDBY_REQUIRED = 1,
    PROBE_BAYER_UNAVAILABLE,
    PROBE_STANDBY_LOST,
    PROBE_RECORDING_TIMEOUT,
    PROBE_AUTO_CLIP_UNAVAILABLE,
    PROBE_STOP_TIMEOUT,
    PROBE_REDIRECT_ALLOC,
    PROBE_REDIRECT_SECOND_SLOT,
    PROBE_CANON_CARD_FULL,
    PROBE_ML_CARD_FULL,
};

#ifdef RAWPROBE_REDIRECT
static enum probe_failure burst_card_preflight(void)
{
    const uint64_t canon_reserve = 256 * 1024 * 1024;
    const uint64_t raw_reserve = 32 * 1024 * 1024;
    const struct card_info *shooting_card = get_shooting_card();
    const struct card_info *ml_card = get_ml_card();
    uint64_t free_bytes;
    if (get_card_free_bytes(shooting_card, &free_bytes))
    {
        if (free_bytes < canon_reserve)
            return PROBE_CANON_CARD_FULL;
        if (shooting_card == ml_card && free_bytes < canon_reserve + raw_reserve)
            return PROBE_ML_CARD_FULL;
    }
    if (shooting_card != ml_card && get_card_free_bytes(ml_card, &free_bytes) && free_bytes < raw_reserve)
        return PROBE_ML_CARD_FULL;
    return 0;
}
#endif

static void report_failure(uint32_t result[4], enum probe_failure failure)
{
    result[0] = 0x4d4a50e1;
    result[1] = failure;
    result[2] = (!!lv) | (!!is_movie_mode() << 1) |
                (!!RECORDING_CUSTOM << 2) | (!!raw_lv_is_enabled() << 3);
    result[3] = canon_recording_state();
}

void rawprobe_run(uint32_t result[4])
{
    /* Stream the small capture through existing PTP response words. */
    unsigned int sample_words = export_frames * PEPPER_EXPORT_WORDS;
    unsigned int route_end = sample_words + COUNT(pepper_route);
    unsigned int reader_end = route_end + COUNT(pepper_reader_export);
    unsigned int export_words = reader_end + COUNT(pepper_setup_export);
    if (export_ready && export_word < export_words)
    {
        result[0] = 0x4d4a50b0;
        for (unsigned int i = 1; i < 4 && export_word < export_words; i++)
        {
            if (export_word < sample_words)
                result[i] = pepper_export[export_word / PEPPER_EXPORT_WORDS][export_word % PEPPER_EXPORT_WORDS];
            else if (export_word < route_end)
                result[i] = pepper_route[export_word - sample_words];
            else if (export_word < reader_end)
                result[i] = pepper_reader_export[export_word - route_end];
            else
                result[i] = pepper_setup_export[export_word - reader_end];
            export_word++;
        }
        return;
    }
    export_frames = export_word = export_ready = 0;
#if defined(RAWPROBE_WRITER_HOOK) && defined(RAWPROBE_READER_HOOK)
#if defined(RAWPROBE_REDIRECT)
    result[0] = 0x4d4a5054;
#elif defined(RAWPROBE_READER_START_HOOK)
    result[0] = 0x4d4a5051;
#else
    result[0] = 0x4d4a5050;
#endif
#elif defined(RAWPROBE_WRITER_HOOK)
    result[0] = 0x4d4a504f;
#else
    result[0] = 0x4d4a504e;
#endif
    if (!lv || !is_movie_mode() || RECORDING_CUSTOM || raw_lv_is_enabled())
    {
        report_failure(result, PROBE_STANDBY_REQUIRED);
        return;
    }

#ifdef RAWPROBE_AUTO_CLIP
    if (auto_clip_used || RECORDING || gui_menu_shown() || get_halfshutter_pressed() ||
        video_mode_resolution != 3 || video_mode_fps != 25)
    {
        report_failure(result, PROBE_AUTO_CLIP_UNAVAILABLE);
        return;
    }
    auto_clip_used = 1;
    int start_sent = 0;
    uint32_t recording_start = 0;
#ifdef RAWPROBE_MANUAL_START
    const unsigned int start_timeout = 40000;
#else
    const unsigned int start_timeout = 3500;
#endif
#else
    const unsigned int start_timeout = 40000;
#endif

#ifdef RAWPROBE_REDIRECT
    enum probe_failure storage_failure = burst_card_preflight();
    if (storage_failure)
    {
        report_failure(result, storage_failure);
        return;
    }
    memset(&pepper_setup_export[PEPPER_REDIRECT_OFFSET], 0, 12 * sizeof(uint32_t));
    if (!raw_5d4_redirect_reserve_slot(0))
    {
        report_failure(result, PROBE_REDIRECT_ALLOC);
        return;
    }
#endif
    raw_lv_request();
    if (!raw_lv_is_enabled() || !lv_raw_get_buffer())
    {
        report_failure(result, PROBE_BAYER_UNAVAILABLE);
        goto release;
    }

#ifdef RAWPROBE_AUTO_CLIP
    if (RECORDING || !lv || gui_menu_shown() || get_halfshutter_pressed())
    {
        report_failure(result, PROBE_AUTO_CLIP_UNAVAILABLE);
        goto release;
    }
#ifndef RAWPROBE_MANUAL_START
    fake_simple_button(RECORD_BUTTON_5D4);
    start_sent = 1;
#endif
#endif
    uint32_t start = get_ms_clock();
    while (lv && is_movie_mode() && !RECORDING_CUSTOM && canon_recording_state() < 2 &&
           (uint32_t)get_ms_clock() - start < start_timeout)
        msleep(20);
    if (!lv || !is_movie_mode() || RECORDING_CUSTOM)
    {
        report_failure(result, PROBE_STANDBY_LOST);
        goto release;
    }
    if (canon_recording_state() < 2)
    {
        report_failure(result, PROBE_RECORDING_TIMEOUT);
        goto release;
    }
#ifdef RAWPROBE_AUTO_CLIP
    recording_start = get_ms_clock();
    start_sent = 1;
#endif

#ifdef RAWPROBE_REDIRECT
    /* FIO allocations before and during a Canon clip can use different address halves. */
    if (!raw_5d4_redirect_reserve_slot(1))
    {
        report_failure(result, PROBE_REDIRECT_SECOND_SLOT);
        goto release;
    }
#endif
    start = get_ms_clock();
    unsigned int first = raw_5d4_write_completions(), observed = first;
    unsigned int valid = 0, changes = 0;
    uint32_t last_hash = 0, requests = 0, previous_sequence = 0;
    uintptr_t previous_encoder = 0;
    struct pepper_probe pepper_probe = {0};
    struct pepper_reader reader = {0};
    capture_pepper_route();
    capture_pepper_reader_route(&reader);
    memset(pepper_setup_export, 0, sizeof(pepper_setup_export));
    capture_pepper_setup(&pepper_setup_export[0], 0x18c20, &pepper_setup_export[21]);
    capture_pepper_setup(&pepper_setup_export[4], 0x18c3c, NULL);
    pepper_setup_export[8] = shamem_read(0xd0037010);
    pepper_setup_export[9] = shamem_read(0xd0037014);
    pepper_setup_export[10] = shamem_read(0xd0037018);
    capture_direct_ss_setup(&pepper_setup_export[11]);
    unsigned int descriptor_phases = 0;
    unsigned int width = 0, height = 0, bpp = 0;
    /* DirectSSCaptureDriverSub programs +0xd0 and +0xd8 through the
     * engine-core EDMAC services before connecting the reader. */
    pepper_setup_export[25] = shamem_read(0xd0058cd0);
    pepper_setup_export[26] = shamem_read(0xd0058cd8);
    pepper_setup_export[27] = shamem_read(0xd00580d0);
    pepper_setup_export[28] = shamem_read(0xd00580d8);
#ifdef RAWPROBE_WRITER_HOOK
    int writer_hook_installed = raw_5d4_writer_trace_start();
#ifdef RAWPROBE_READER_HOOK
    int reader_hook_installed = raw_5d4_reader_trace_start();
#ifdef RAWPROBE_READER_START_HOOK
    int reader_start_hook_installed = raw_5d4_reader_start_trace_start();
#ifdef RAWPROBE_REDIRECT
    raw_5d4_redirect_arm();
#endif
#endif
#endif
#endif
    while (lv && canon_recording_state() >= 2 && !RECORDING_CUSTOM &&
           (uint32_t)get_ms_clock() - start < 2200)
    {
        uintptr_t encoder = *(const volatile uint32_t *)0xef28;
        const volatile uint32_t *sequence = encoder_sequence(encoder);
        if (sequence)
        {
            uint32_t current = *sequence;
            if (encoder == *(const volatile uint32_t *)0xef28)
            {
                uint32_t delta = current - previous_sequence;
                if (encoder == previous_encoder && delta <= 127)
                    requests += delta;
                previous_encoder = encoder;
                previous_sequence = current;
            }
        }
        else
            previous_encoder = 0;
        uint32_t pepper, mem1;
        if (bayer_destinations(&pepper, &mem1))
            descriptor_phases |= 1u << !!mem1;
        sample_pepper_addresses();
        sample_pepper(&pepper_probe);
        sample_pepper_reader(&reader);
        unsigned int write = raw_5d4_write_completions();
        if (write != observed && raw_lv_is_enabled())
        {
            uintptr_t buffer = (uintptr_t)lv_raw_get_buffer();
            width = lv_raw_get_width();
            height = lv_raw_get_height();
            bpp = lv_raw_get_bits_per_pixel();
            uint32_t hash;
            if (rawprobe_fingerprint(buffer, width, height, bpp,
                                     shamem_read(0xd0026408), shamem_read(0xd0026410),
                                     *(const volatile uint32_t *)0xd0026400, write, &hash))
            {
                changes += valid && last_hash != hash;
                last_hash = hash;
                valid++;
                observed = write;
            }
        }
        msleep(5);
    }
#ifdef RAWPROBE_WRITER_HOOK
#ifdef RAWPROBE_READER_HOOK
#ifdef RAWPROBE_READER_START_HOOK
    pepper_setup_export[PEPPER_READER_START_OFFSET] = reader_start_hook_installed;
    if (reader_start_hook_installed)
    {
        unsigned int rows = raw_5d4_reader_start_trace_stop(pepper_reader_start_trace, COUNT(pepper_reader_start_trace));
        pepper_setup_export[PEPPER_READER_START_OFFSET + 1] = rows;
        memcpy(&pepper_setup_export[PEPPER_READER_START_OFFSET + 2],
               pepper_reader_start_trace, rows * sizeof(pepper_reader_start_trace[0]));
    }
#endif
    pepper_setup_export[PEPPER_READER_COMPLETION_OFFSET] = reader_hook_installed;
    if (reader_hook_installed)
    {
        unsigned int rows = raw_5d4_reader_trace_stop(pepper_reader_trace, COUNT(pepper_reader_trace));
        pepper_setup_export[PEPPER_READER_COMPLETION_OFFSET + 1] = rows;
        memcpy(&pepper_setup_export[PEPPER_READER_COMPLETION_OFFSET + 2],
               pepper_reader_trace, rows * sizeof(pepper_reader_trace[0]));
    }
#endif
    pepper_setup_export[PEPPER_WRITER_OFFSET] = writer_hook_installed;
    if (writer_hook_installed)
    {
        unsigned int rows = raw_5d4_writer_trace_stop(pepper_writer_trace, COUNT(pepper_writer_trace));
        pepper_setup_export[PEPPER_WRITER_OFFSET + 1] = rows;
        memcpy(&pepper_setup_export[PEPPER_WRITER_OFFSET + 2],
               pepper_writer_trace, rows * sizeof(pepper_writer_trace[0]));
    }
#endif
    result[1] = export_frames |
                (MIN(raw_5d4_write_completions() - first, 63u) << 7) |
                (MIN(valid, 63u) << 13) | (MIN(changes, 63u) << 19) |
                (MIN(requests, 63u) << 25);
    result[1] |= ((descriptor_phases & 1) << 31) | ((descriptor_phases & 2) << 5);
    for (unsigned int slot = 0; slot < 2; slot++)
        result[2 + slot] = MIN(pepper_probe.valid[slot], 255u) |
                           (MIN(pepper_probe.changed[slot], 255u) << 8) |
                           (MIN(pepper_probe.switches[slot], 255u) << 16) |
                           (MIN(pepper_probe.progressed_switches[slot], 255u) << 24);

    const uint32_t reader_words[] = {
        reader.channel_code, reader.geometry,
        reader.endpoints[0], reader.endpoints[1], reader.endpoints[2],
        reader.endpoints[3], reader.endpoints[4],
        reader.advancing_polls, reader.slot_polls[0], reader.slot_polls[1],
        reader.slot_switches, reader.writer_same_slot_polls,
        reader.max_offset[0], reader.max_offset[1],
        reader.state_bits, reader.live_changes,
        reader.selector_control, reader.reader_ahead_polls,
    };
    memcpy(pepper_reader_export, reader_words, sizeof(pepper_reader_export));
    pepper_setup_export[29] = pepper_probe.max_write_offset[0];
    pepper_setup_export[30] = pepper_probe.max_write_offset[1];
    pepper_setup_export[31] = pepper_probe.tail_samples[0];
    pepper_setup_export[32] = pepper_probe.tail_samples[1];
    pepper_setup_export[33] = pepper_probe.tail_poll_windows;
    pepper_setup_export[34] = pepper_probe.reuse_lower_us[0];
    pepper_setup_export[35] = pepper_probe.reuse_upper_us[0];
    pepper_setup_export[36] = pepper_probe.reuse_lower_us[1];
    pepper_setup_export[37] = pepper_probe.reuse_upper_us[1];
    export_ready = 1;

release:
#ifdef RAWPROBE_AUTO_CLIP
    if (start_sent && RECORDING_H264 && !RECORDING_CUSTOM)
    {
        while (recording_start && RECORDING_H264_STARTED &&
               (uint32_t)get_ms_clock() - recording_start < 1000)
            msleep(20);
        if (RECORDING_H264_STARTED && !RECORDING_CUSTOM)
            fake_simple_button(RECORD_BUTTON_5D4);
        uint32_t stop_start = get_ms_clock();
        while (RECORDING_H264 && (uint32_t)get_ms_clock() - stop_start < 8000)
            msleep(20);
        if (RECORDING_H264)
        {
#ifdef RAWPROBE_REDIRECT
            if (export_ready)
                pepper_setup_export[PEPPER_REDIRECT_OFFSET + 12] = 1;
            else if (result[0] != 0x4d4a50e1)
                report_failure(result, PROBE_STOP_TIMEOUT);
#else
            export_ready = 0;
            report_failure(result, PROBE_STOP_TIMEOUT);
#endif
        }
    }
#endif
    raw_lv_release();
#ifdef RAWPROBE_REDIRECT
    raw_5d4_redirect_finish_pair(&pepper_setup_export[PEPPER_REDIRECT_OFFSET]);
#endif
}
