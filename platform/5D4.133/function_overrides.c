#include <dryos.h>
#include <property.h>
#include <bmp.h>
#include <config.h>
#include <consts.h>
#include <lens.h>
#include <tasks.h>
#include "platform/edmac_geometry.h"
#include "platform/live_buffers.h"
#include <patch.h>
#include <timer.h>
#include <propvalues.h>
#include <fio-ml.h>
#include "platform/canon_calls.h"

int task_create_optional(const char *name, uint32_t priority, uint32_t stack_size,
                         void (*entry)(void *), void *arg)
{
    /* Match the context check in task_create before entering the kernel. */
    if ((int32_t)MEM(0x4580) > 0 || !name || !entry || !stack_size ||
        priority < 1 || priority > 32)
        return 0;

    /* Use the normal DryOS stack pool and flags from the Canon wrapper. */
    int task_id = canon_task_allocate(entry, arg, NULL, stack_size, priority, 0, name);
    if (task_id == -1)
    {
        DryosDebugMsg(0, 15, "optional task %s: no slot or stack", name);
        return 0;
    }

    /* The activation routine fails only if this generation of the task
     * already has no live slot. The ID has not been published to callers. */
    if (canon_task_activate(task_id) != 0)
    {
        DryosDebugMsg(0, 15, "optional task %s: activation failed", name);
        return 0;
    }
    return 1;
}

int halfshutter_5d4(void)
{
    const volatile uint8_t *mgr = *(const volatile uint8_t *volatile *)EVENT_MGR_SLOT;
    return mgr && *(const volatile uint32_t *)(mgr + EVENT_MGR_SW1_OFFSET) == 1;
}

enum { PEPPER_BYTES = 6156 * 2166 };
enum pepper_redirect_state {
    REDIRECT_IDLE, REDIRECT_ARMED, REDIRECT_WRITER, REDIRECT_READER, REDIRECT_COMPLETE,
};
static const uint32_t pepper_source[] = {0x43b50000, 0x761a8000};
static const uint32_t redirect_sample = 0xc1d45a7b;
static struct pepper_redirect {
    enum pepper_redirect_state state;
    void *allocation;
    uint32_t address;
    uint32_t writer_tick, reader_tick, done_tick;
    unsigned int order;
} redirect_slots[COUNT(pepper_source)];
static unsigned int redirect_started;

static struct pepper_redirect *redirect_for_source(uint32_t address)
{
    unsigned int slot = !!(address & 0x20000000);
    return address == pepper_source[slot] ? &redirect_slots[slot] : NULL;
}

/* Continuous recorder (raw4k module): a pool of ML-owned frames. Each Canon
 * slot has at most one ML frame in flight: writer request -> reader start
 * (~52 ms later) -> reader completion (~27 ms later). Canon's next writer
 * request for the same slot follows completion by about 0.5 ms. A buffer is
 * only used for the Canon slot with the same address bit 29, because Canon
 * branches on that bit for MEM1 handling. */
enum { REC_MAX_BUFFERS = 48 };
enum rec_buffer_state { REC_FREE, REC_WRITER, REC_READER, REC_DONE, REC_USER };
static struct rec_buffer {
    uint32_t address;
    uint32_t writer_tick;
    uint8_t state;
} rec_buffers[REC_MAX_BUFFERS];
static unsigned int rec_buffer_count;
static int rec_active;
static int rec_inflight[COUNT(pepper_source)] = {-1, -1};
static uint8_t rec_queue[REC_MAX_BUFFERS];
static unsigned int rec_queue_head, rec_queue_tail;
static uint32_t rec_stats[5]; /* writer requests, captured, no free buffer, reader not redirected, lost */

static void rec_queue_done(int index)
{
    rec_buffers[index].state = REC_DONE;
    rec_queue[rec_queue_tail % REC_MAX_BUFFERS] = index;
    rec_queue_tail++;
    rec_stats[1]++;
}

/* Interrupts masked. Writer request for Canon slot 'canon'; returns the
 * replacement address or 0. */
static uint32_t rec_writer_request(unsigned int canon)
{
    rec_stats[0]++;
    int previous = rec_inflight[canon];
    rec_inflight[canon] = -1;
    if (previous >= 0)
    {
        struct rec_buffer *buffer = &rec_buffers[previous];
        if (buffer->state == REC_WRITER)
        {
            /* Canon's reader used its own slot. The DMA write ended
             * about 50 ms ago, so the frame in our buffer is complete. */
            rec_stats[3]++;
            rec_queue_done(previous);
        }
        else if (buffer->state == REC_READER)
        {
            /* Completion not observed: keep the buffer pinned. */
            rec_stats[4]++;
        }
    }
    if (!rec_active)
        return 0;
    for (unsigned int i = 0; i < rec_buffer_count; i++)
    {
        struct rec_buffer *buffer = &rec_buffers[i];
        if (buffer->state == REC_FREE && !!(buffer->address & 0x20000000) == canon)
        {
            buffer->state = REC_WRITER;
            buffer->writer_tick = (uint32_t)get_us_clock();
            rec_inflight[canon] = i;
            return buffer->address;
        }
    }
    rec_stats[2]++;
    return 0;
}

/* Called with interrupts masked and an idle reader. The next writer
 * may already own the Canon slot. Recycle a late frame without putting
 * an older timestamp behind newer frames or clearing the new owner. */
static void rec_reader_complete(uint32_t end)
{
    if (end < PEPPER_BYTES) return;
    uint32_t address = (end - PEPPER_BYTES) | 0x40000000;
    unsigned int canon = !!(address & 0x20000000);
    for (unsigned int i = 0; i < rec_buffer_count; i++)
    {
        struct rec_buffer *buffer = &rec_buffers[i];
        if (buffer->state != REC_READER || buffer->address != address) continue;
        if (rec_inflight[canon] == (int)i)
        {
            rec_inflight[canon] = -1;
            rec_queue_done(i);
        }
        else
            buffer->state = REC_FREE; /* already counted lost at rollover */
        return;
    }
}

/* CaptureResource dispatches Update at +0x30 through the RAM pointer at 0x842c.
 * Keep the wrapper and its table resident even after the USB probe is unloaded. */
enum { BAYER_PATH_ENTRIES = 18, BAYER_UPDATE_INDEX = 0x30 / 4, BAYER_TRACE_LIMIT = 64 };
static const uint32_t *volatile *const bayer_path = (const uint32_t *volatile *)0x842c;
static const uint32_t *const canon_bayer_path = (const uint32_t *)0xfede36e4;
static uint32_t bayer_trace_path[BAYER_PATH_ENTRIES];
static uint32_t bayer_trace[BAYER_TRACE_LIMIT][2];
static unsigned int bayer_trace_count;
static int bayer_trace_active;

extern int canon_bayer_raw_update(void *request);
static int redirect_hooks_installed(void);
uint64_t raw_5d4_rec_finish(uint32_t *registered);
int raw_5d4_writer_trace_start(void);
int raw_5d4_reader_trace_start(void);
int raw_5d4_reader_start_trace_start(void);
unsigned int raw_5d4_writer_trace_stop(uint32_t (*output)[2], unsigned int capacity);
unsigned int raw_5d4_reader_trace_stop(uint32_t (*output)[5], unsigned int capacity);
unsigned int raw_5d4_reader_start_trace_stop(uint32_t (*output)[2], unsigned int capacity);

static int trace_bayer_update(void *request)
{
    volatile uint32_t *address = (volatile uint32_t *)request + 0x70 / 4;
    uint32_t irq = cli();
    if (bayer_trace_active && bayer_trace_count < BAYER_TRACE_LIMIT)
    {
        bayer_trace[bayer_trace_count][0] = (uint32_t)get_us_clock();
        bayer_trace[bayer_trace_count][1] = *address;
        bayer_trace_count++;
    }
    uint32_t source = *address;
    struct pepper_redirect *slot = redirect_for_source(source);
    int redirect = slot && slot->state == REDIRECT_ARMED && RECORDING_H264_STARTED &&
                   !RECORDING_CUSTOM && redirect_hooks_installed();
    uint32_t target = 0;
    if (redirect)
    {
        slot->state = REDIRECT_WRITER;
        slot->order = ++redirect_started;
        slot->writer_tick = (uint32_t)get_us_clock();
        target = slot->address;
        *address = target;
    }
    else if (slot && rec_buffer_count && RECORDING_H264_STARTED && !RECORDING_CUSTOM &&
             redirect_hooks_installed())
    {
        target = rec_writer_request(slot - redirect_slots);
        redirect = target != 0;
        if (redirect)
            *address = target;
    }
    sei(irq);
    int result = canon_bayer_raw_update(request);
    irq = cli();
    /* Update copies the selected source into the pending job. Restore
     * the request only if Canon has left our substitution in place. */
    if (redirect && *address == target)
        *address = source;
    sei(irq);
    return result;
}

int raw_5d4_writer_trace_start(void)
{
    uint32_t irq = cli();
    int installed = !bayer_trace_active && *bayer_path == canon_bayer_path &&
                    canon_bayer_path[BAYER_UPDATE_INDEX] == (uintptr_t)canon_bayer_raw_update;
    if (installed)
    {
        memcpy(bayer_trace_path, canon_bayer_path, sizeof(bayer_trace_path));
        bayer_trace_path[BAYER_UPDATE_INDEX] = (uintptr_t)trace_bayer_update;
        bayer_trace_count = 0;
        bayer_trace_active = 1;
        *bayer_path = bayer_trace_path;
    }
    sei(irq);
    return installed;
}

unsigned int raw_5d4_writer_trace_stop(uint32_t (*output)[2], unsigned int capacity)
{
    uint32_t irq = cli();
    if (!bayer_trace_active)
    {
        sei(irq);
        return 0;
    }
    if (*bayer_path == bayer_trace_path)
        *bayer_path = canon_bayer_path;
    bayer_trace_active = 0;
    unsigned int count = MIN(bayer_trace_count, capacity);
    memcpy(output, bayer_trace, count * sizeof(bayer_trace[0]));
    sei(irq);
    return count;
}

/* LvVram4K60p completion reaches the main core through mailbox group 0x20008. */
typedef void (*lv_vram_complete_fn)(void *, uint32_t);
static lv_vram_complete_fn volatile *const lv_vram_complete = (void *)0x10cf8;
extern void canon_4k_vram_complete(void *context, uint32_t event);
static uint32_t reader_trace[BAYER_TRACE_LIMIT][5];
static unsigned int reader_trace_count;
static int reader_trace_active;

static void trace_4k_vram_complete(void *context, uint32_t arg)
{
    const volatile uint32_t *dma = (const volatile uint32_t *)0xd0058c00;
    uint32_t irq = cli();
    if (dma[0] == 0)
    {
        uint32_t end = dma[2] & 0x3fffffff;
        for (unsigned int i = 0; i < COUNT(redirect_slots); i++)
        {
            struct pepper_redirect *slot = &redirect_slots[i];
            if (slot->state == REDIRECT_READER && end == (slot->address & 0x3fffffff) + PEPPER_BYTES)
            {
                slot->done_tick = (uint32_t)get_us_clock();
                slot->state = REDIRECT_COMPLETE;
            }
        }
        rec_reader_complete(end);
    }
    if (reader_trace_active && reader_trace_count < BAYER_TRACE_LIMIT)
    {
        uint32_t *record = reader_trace[reader_trace_count++];
        record[0] = (uint32_t)get_us_clock();
        record[1] = (uintptr_t)context;
        record[2] = dma[0];
        record[3] = dma[2] & 0x3fffffff;
        record[4] = *(const volatile uint32_t *)0xd0058008 & 0x3fffffff;
    }
    sei(irq);
    /* The mailbox trampoline branches through r1. Preserve the value
     * Canon's handler would see in that register with the stock pointer. */
    if (arg == (uintptr_t)trace_4k_vram_complete)
        arg = (uintptr_t)canon_4k_vram_complete;
    canon_4k_vram_complete(context, arg);
}

int raw_5d4_reader_trace_start(void)
{
    uint32_t irq = cli();
    int installed = !reader_trace_active && *lv_vram_complete == canon_4k_vram_complete;
    if (installed)
    {
        reader_trace_count = 0;
        reader_trace_active = 1;
        *lv_vram_complete = trace_4k_vram_complete;
    }
    sei(irq);
    return installed;
}

unsigned int raw_5d4_reader_trace_stop(uint32_t (*output)[5], unsigned int capacity)
{
    uint32_t irq = cli();
    if (!reader_trace_active)
    {
        sei(irq);
        return 0;
    }
    if (*lv_vram_complete == trace_4k_vram_complete)
        *lv_vram_complete = canon_4k_vram_complete;
    reader_trace_active = 0;
    unsigned int count = MIN(reader_trace_count, capacity);
    memcpy(output, reader_trace, count * sizeof(reader_trace[0]));
    sei(irq);
    return count;
}

/* The 4K stage uses DryOS's 5-input, 5-state transition table. */
enum { READER_STAGE_TABLE_WORDS = 5 * 5 * 2, READER_START_HANDLER = 7 * 2 + 1 };
static volatile uint32_t *const reader_stage_root = (void *)0x7bc8;
static const uint32_t *const canon_reader_table = (const uint32_t *)0xfeb60734;
static uint32_t reader_start_table[READER_STAGE_TABLE_WORDS];
static uint32_t reader_start_trace[BAYER_TRACE_LIMIT][2];
static unsigned int reader_start_count;
static volatile uint32_t *reader_start_fsm;
static int reader_start_active;

extern int canon_4k_reader_stage_start(uint32_t arg0, uint32_t arg1, uint32_t flags);

/* Call with interrupts masked so trace teardown cannot race this check. */
static int redirect_hooks_installed(void)
{
    if (!bayer_trace_active || *bayer_path != bayer_trace_path ||
        !reader_trace_active || *lv_vram_complete != trace_4k_vram_complete ||
        !reader_start_active)
        return 0;

    uint32_t stage_address = *reader_stage_root;
    return stage_address >= 0x4000 && stage_address <= 0x01ffffdc && !(stage_address & 3) &&
           ((const volatile uint32_t *)stage_address)[2] == (uintptr_t)reader_start_fsm &&
           reader_start_fsm[4] == (uintptr_t)reader_start_table;
}

static int trace_4k_reader_start(uint32_t arg0, uint32_t arg1, uint32_t flags)
{
    uint32_t irq = cli();
    uint32_t stage_address = *reader_stage_root;
    volatile uint32_t *stage = (volatile uint32_t *)stage_address;
    int valid = reader_start_active && stage_address >= 0x4000 && stage_address <= 0x01ffffdc &&
        !(stage_address & 3) && stage[2] == (uintptr_t)reader_start_fsm &&
        (stage[6] | flags) == 5;
    if (valid && reader_start_count < BAYER_TRACE_LIMIT)
    {
        reader_start_trace[reader_start_count][0] = (uint32_t)get_us_clock();
        reader_start_trace[reader_start_count][1] = stage[8];
        reader_start_count++;
    }
    uint32_t source = valid ? stage[8] : 0;
    struct pepper_redirect *slot = redirect_for_source(source);
    uint32_t target = 0;
    if (slot && slot->state == REDIRECT_WRITER && RECORDING_H264_STARTED &&
        !RECORDING_CUSTOM && redirect_hooks_installed())
    {
        uint32_t now = (uint32_t)get_us_clock();
        uint32_t age = now - slot->writer_tick;
        if (age >= 40000 && age < 70000)
        {
            slot->reader_tick = now;
            slot->state = REDIRECT_READER;
            target = slot->address;
            stage[8] = target;
        }
    }
    else if (slot && RECORDING_H264_STARTED && !RECORDING_CUSTOM && redirect_hooks_installed())
    {
        int index = rec_inflight[slot - redirect_slots];
        if (index >= 0 && rec_buffers[index].state == REC_WRITER)
        {
            uint32_t age = (uint32_t)get_us_clock() - rec_buffers[index].writer_tick;
            if (age >= 40000 && age < 70000)
            {
                rec_buffers[index].state = REC_READER;
                target = rec_buffers[index].address;
                stage[8] = target;
            }
        }
    }
    sei(irq);
    int result = canon_4k_reader_stage_start(arg0, arg1, flags);
    irq = cli();
    /* The stage submits a copy of the address to the reader job.
     * Never restore over a replaced stage or a newer address. */
    if (target && *reader_stage_root == stage_address && stage[8] == target)
        stage[8] = source;
    sei(irq);
    return result;
}

int raw_5d4_reader_start_trace_start(void)
{
    uint32_t irq = cli();
    uint32_t stage_address = *reader_stage_root;
    int installed = 0;
    if (!reader_start_active && stage_address >= 0x4000 && stage_address <= 0x01ffffdc &&
        !(stage_address & 3))
    {
        uint32_t fsm_address = ((const volatile uint32_t *)stage_address)[2];
        if (fsm_address >= 0x4000 && fsm_address <= 0x01ffffe0 && !(fsm_address & 3))
        {
            volatile uint32_t *fsm = (volatile uint32_t *)fsm_address;
            if (fsm[3] == 0x20b7 && fsm[4] == (uintptr_t)canon_reader_table &&
                fsm[5] == 5 && fsm[6] == 5 &&
                canon_reader_table[READER_START_HANDLER] == (uintptr_t)canon_4k_reader_stage_start)
            {
                memcpy(reader_start_table, canon_reader_table, sizeof(reader_start_table));
                reader_start_table[READER_START_HANDLER] = (uintptr_t)trace_4k_reader_start;
                reader_start_count = 0;
                reader_start_fsm = fsm;
                reader_start_active = 1;
                fsm[4] = (uintptr_t)reader_start_table;
                installed = 1;
            }
        }
    }
    sei(irq);
    return installed;
}

unsigned int raw_5d4_reader_start_trace_stop(uint32_t (*output)[2], unsigned int capacity)
{
    uint32_t irq = cli();
    if (!reader_start_active)
    {
        sei(irq);
        return 0;
    }
    uint32_t stage_address = *reader_stage_root;
    if (stage_address >= 0x4000 && stage_address <= 0x01ffffdc && !(stage_address & 3) &&
        ((const volatile uint32_t *)stage_address)[2] == (uintptr_t)reader_start_fsm &&
        reader_start_fsm[4] == (uintptr_t)reader_start_table)
        reader_start_fsm[4] = (uintptr_t)canon_reader_table;
    reader_start_active = 0;
    unsigned int count = MIN(reader_start_count, capacity);
    memcpy(output, reader_start_trace, count * sizeof(reader_start_trace[0]));
    sei(irq);
    return count;
}

int raw_5d4_redirect_reserve_slot(int active)
{
    if (RECORDING_CUSTOM || (active ? !RECORDING_H264_STARTED : RECORDING))
        return 0;
    if ((redirect_slots[0].allocation != NULL) + (redirect_slots[1].allocation != NULL) != active)
        return 0;

    void *allocation = fio_malloc(PEPPER_BYTES + 63);
    if (!allocation)
        return 0;
    uintptr_t address = (uintptr_t)UNCACHEABLE(((uintptr_t)allocation + 63) & ~(uintptr_t)63);
    /* Preserve the destination bit Canon tests against MEM1. */
    unsigned int index = !!(address & 0x20000000);
    struct pepper_redirect *slot = &redirect_slots[index];
    uintptr_t region_end = index ? 0x80000000 : 0x60000000;
    if (slot->allocation || address < 0x40004000 || address > region_end - PEPPER_BYTES ||
        (address < pepper_source[index] + PEPPER_BYTES && address + PEPPER_BYTES > pepper_source[index]))
    {
        fio_free(allocation);
        return 0;
    }

    uint32_t *frame = (uint32_t *)address;
    frame[0] = redirect_sample;
    frame[PEPPER_BYTES / 4 - 1] = redirect_sample;
    *slot = (struct pepper_redirect){ .allocation = allocation, .address = address };
    return 1;
}

int raw_5d4_redirect_arm(void)
{
    uint32_t irq = cli();
    int ready = redirect_slots[0].allocation && redirect_slots[1].allocation &&
                redirect_slots[0].state == REDIRECT_IDLE && redirect_slots[1].state == REDIRECT_IDLE &&
                redirect_hooks_installed() &&
                RECORDING_H264_STARTED && !RECORDING_CUSTOM &&
                video_mode_resolution == 3 && video_mode_fps == 25 &&
                shamem_read(0xd0058010) == 0x0875180c && shamem_read(0xd0058c10) == 0x0875180c;
    if (ready)
    {
        redirect_started = 0;
        redirect_slots[0].state = redirect_slots[1].state = REDIRECT_ARMED;
    }
    sei(irq);
    return ready;
}

static void save_redirect_frame(uint32_t result[6], const char *path, const char *temp)
{
    const uint32_t *frame = (const uint32_t *)result[1];
    if (frame[0] != redirect_sample &&
        frame[PEPPER_BYTES / 4 - 1] != redirect_sample)
    {
        uint32_t size = 0;
        if (FIO_GetFileSize(path, &size) && FIO_GetFileSize(temp, &size))
        {
            FILE *file = FIO_CreateFile(temp);
            if (file)
            {
                int written = FIO_WriteFile(file, frame, PEPPER_BYTES);
                FIO_CloseFile(file);
                if (written == PEPPER_BYTES && !FIO_RenameFile(temp, path))
                    result[5] = PEPPER_BYTES;
                else
                    FIO_RemoveFile(temp);
            }
        }
    }
}

void raw_5d4_redirect_finish_pair(uint32_t result[12])
{
    static const char *const paths[] = {"ML/LOGS/PEPADJ1.RAW", "ML/LOGS/PEPADJ2.RAW"};
    static const char *const temps[] = {"ML/LOGS/PEPADJ1.TMP", "ML/LOGS/PEPADJ2.TMP"};
    uint32_t irq = cli();
    struct pepper_redirect slots[2];
    memcpy(slots, redirect_slots, sizeof(slots));
    redirect_slots[0].state = redirect_slots[1].state = REDIRECT_IDLE;
    sei(irq);

    unsigned int first = slots[1].order == 1 || (!slots[0].allocation && slots[1].allocation);
    for (unsigned int i = 0; i < COUNT(slots); i++)
    {
        unsigned int index = first ^ i;
        const struct pepper_redirect *slot = &slots[index];
        uint32_t *record = result + i * 6;
        if (!slot->allocation)
            continue;
        record[0] = slot->state;
        record[1] = slot->address;
        record[2] = slot->writer_tick;
        record[3] = slot->reader_tick;
        record[4] = slot->done_tick;
        if (!RECORDING && slot->state == REDIRECT_COMPLETE)
            save_redirect_frame(record, paths[i], temps[i]);

        /* Pin memory until restart if the engine may still own the buffer. */
        if (slot->state != REDIRECT_WRITER && slot->state != REDIRECT_READER &&
            (!RECORDING || slot->state == REDIRECT_IDLE || slot->state == REDIRECT_ARMED))
        {
            fio_free(slot->allocation);
            redirect_slots[index].allocation = NULL;
        }
    }
}

#include "platform/port_helpers.h"

void LoadCalendarFromRTC(struct tm *tm)
{
    /* FE5F432E and FE5F4424 supply four arguments and a 40-byte tm. */
    _LoadCalendarFromRTC(tm, 0, 0, 16);
}

void fsuDecodePartitionTable(void *entry, struct partition_table *out)
{
    partition_5d4_decode(entry, out);
}

extern unsigned int task_max;
int get_task_info_by_id(int exact, int task_id, void *task_attr)
{
    int index = task_5d4_index(task_id, task_max);
    if (!first_task || !task_attr || index < 0) return -1;
    struct task *task = &first_task[index];
    uint32_t id = task->taskId;
    if (task->self != task || !task_5d4_matches(task_id, id, exact)) return -1;
    return _get_task_info_by_id(id, task_attr);
}

volatile unsigned int rejected_5d4_reg, rejected_5d4_writes, rejected_5d4_dma;
volatile int rejected_5d4_bpp, rejected_5d4_gain;

extern void canon_edmac_address_now(unsigned channel, void *address);
extern void canon_edmac_geometry_now(unsigned channel, const struct edmac_info *info);
extern void canon_edmac_flags_now(unsigned channel, unsigned flags);

/* Like SetEDmac on other ports, the caller owns the channel and buffer.
 * No route, start or interrupt changes. Check the complete transfer envelope
 * before the first write. Never pass legacy D4/D5 flags to Canon. */
void SetEDmac(unsigned channel, void *address, struct edmac_info *ptr, int flags)
{
    const uint32_t (*table)[2] = (const uint32_t (*)[2])0xfeb82484;
    if (!ptr || ((uintptr_t)ptr & 3) || channel >= 50 || !LV_NON_PAUSED ||
        ml_shutdown_requested || RECORDING_H264_STARTED || RECORDING_CUSTOM)
        goto rejected;

    struct edmac_info info = *ptr;
    if (!edmac_5d4_valid(table[channel][1], flags, (uintptr_t)address, &info))
        goto rejected;

    uint32_t irq = cli();
    if (!MEM(0x9fe8) || edmac_get_state(channel) != 0)
    {
        sei(irq);
        goto rejected;
    }
    canon_edmac_flags_now(channel, flags);
    canon_edmac_address_now(channel, address);
    canon_edmac_geometry_now(channel, &info);
    sei(irq);
    return;
rejected:
    rejected_5d4_dma++;
}

void _EngDrvOut(uint32_t reg, uint32_t value)
{
    if (engio_5d4_single(reg, value))
    {
        uint32_t list[] = {reg, value, 0xffffffff, 0xffffffff};
        engio_write(list);
        return;
    }
    if (LV_NON_PAUSED && !ml_shutdown_requested && NOT_RECORDING &&
        raw_mode_5d4_pair(reg, value))
    {
        uint32_t list[] = {reg, value, 0xffffffff, 0xffffffff};
        if (_engio_write(list) == 1) return;
    }
    rejected_5d4_reg = reg;
    rejected_5d4_writes++;
}

void *dma_memcpy(void *dest, void *srce, size_t n)
{
    /* Use a CPU copy until the 5D4 XDMAC entry point and channel are verified. */
    return memcpy(dest, srce, n);
}

#include "edmac_cpu.inc"

// DIGIC 6 does not use cache-lockdown hooks (patch_cache.c is D45-only),
// but modules like crop_rec reference patch_hook_function.
int patch_hook_function(uintptr_t addr, uint32_t orig_instr,
                        patch_hook_function_cbr hook_function, const char *description)
{
    return -1;
}


/* raw4k module interface. Call from a normal task, not an interrupt. */
int raw_5d4_rec_start(void)
{
    if (rec_buffer_count || bayer_trace_active || reader_trace_active || reader_start_active ||
        !RECORDING_H264_STARTED || RECORDING_CUSTOM ||
        video_mode_resolution != 3 || video_mode_fps != 25 ||
        shamem_read(0xd0058010) != 0x0875180c || shamem_read(0xd0058c10) != 0x0875180c)
        return 0;
    for (unsigned int i = 0; i < COUNT(redirect_slots); i++)
        if (redirect_slots[i].state != REDIRECT_IDLE || redirect_slots[i].allocation)
            return 0;

    uint32_t irq = cli();
    memset(rec_buffers, 0, sizeof(rec_buffers));
    memset(rec_stats, 0, sizeof(rec_stats));
    rec_inflight[0] = rec_inflight[1] = -1;
    rec_queue_head = rec_queue_tail = 0;
    rec_active = 0;
    sei(irq);

    if (raw_5d4_writer_trace_start() && raw_5d4_reader_trace_start() &&
        raw_5d4_reader_start_trace_start())
        return 1;
    raw_5d4_rec_finish(NULL);
    return 0;
}

/* Register an uncached, 64-byte-aligned frame. Returns 1 if accepted. */
int raw_5d4_rec_add_buffer(uint32_t address)
{
    unsigned int half = !!(address & 0x20000000);
    uint32_t region_end = half ? 0x80000000 : 0x60000000;
    if ((address & 63) || address < 0x40004000 || address > region_end - PEPPER_BYTES ||
        (address < pepper_source[half] + PEPPER_BYTES && address + PEPPER_BYTES > pepper_source[half]))
        return 0;

    uint32_t irq = cli();
    int ok = rec_buffer_count < REC_MAX_BUFFERS && redirect_hooks_installed();
    for (unsigned int i = 0; ok && i < rec_buffer_count; i++)
        if (address < rec_buffers[i].address + PEPPER_BYTES && address + PEPPER_BYTES > rec_buffers[i].address)
            ok = 0;
    if (ok)
    {
        rec_buffers[rec_buffer_count] = (struct rec_buffer){ .address = address, .state = REC_FREE };
        rec_buffer_count++;
        rec_active = 1;
    }
    sei(irq);
    return ok;
}

/* Take the oldest completed frame. Returns its index or -1. */
int raw_5d4_rec_pop(uint32_t *address, uint32_t *writer_tick)
{
    int index = -1;
    uint32_t irq = cli();
    if (rec_queue_head != rec_queue_tail)
    {
        index = rec_queue[rec_queue_head % REC_MAX_BUFFERS];
        rec_queue_head++;
        rec_buffers[index].state = REC_USER;
        *address = rec_buffers[index].address;
        *writer_tick = rec_buffers[index].writer_tick;
    }
    sei(irq);
    return index;
}

void raw_5d4_rec_release(int index)
{
    uint32_t irq = cli();
    if (index >= 0 && (unsigned int)index < rec_buffer_count && rec_buffers[index].state == REC_USER)
        rec_buffers[index].state = REC_FREE;
    sei(irq);
}

/* Stop redirecting new frames; in-flight frames still complete. */
void raw_5d4_rec_stop_capture(void)
{
    uint32_t irq = cli();
    rec_active = 0;
    sei(irq);
}

void raw_5d4_rec_get_stats(uint32_t out[5])
{
    uint32_t irq = cli();
    memcpy(out, rec_stats, sizeof(rec_stats));
    sei(irq);
}

/* Restore Canon's tables. Frames left in the queue stay readable with
 * raw_5d4_rec_pop. Returns a mask of buffers the engine may still own:
 * the caller must not free those before restart. */
uint64_t raw_5d4_rec_finish(uint32_t *registered)
{
    raw_5d4_writer_trace_stop(NULL, 0);
    raw_5d4_reader_trace_stop(NULL, 0);
    raw_5d4_reader_start_trace_stop(NULL, 0);

    uint64_t pinned = 0;
    uint32_t irq = cli();
    rec_active = 0;
    uint32_t now = (uint32_t)get_us_clock();
    for (unsigned int i = 0; i < rec_buffer_count; i++)
    {
        struct rec_buffer *buffer = &rec_buffers[i];
        if (buffer->state == REC_WRITER && now - buffer->writer_tick >= 100000)
            rec_queue_done(i);
        else if (buffer->state == REC_WRITER || buffer->state == REC_READER)
            pinned |= (uint64_t)1 << i;
    }
    rec_inflight[0] = rec_inflight[1] = -1;
    if (registered)
        *registered = rec_buffer_count;
    sei(irq);
    return pinned;
}

/* Forget the pool after the caller has popped every frame and freed memory. */
void raw_5d4_rec_reset(void)
{
    uint32_t irq = cli();
    if (!bayer_trace_active && !reader_trace_active && !reader_start_active)
    {
        rec_buffer_count = 0;
        rec_queue_head = rec_queue_tail = 0;
    }
    sei(irq);
}
