#pragma once
#ifndef PROBE_SRM_REQUEST
#include "dryos.h"
#define PROBE_SRM_REQUEST ((void (*)(void (*)(void), volatile uint32_t *))0xfe485e13)
#define PROBE_SRM_RELEASE ((void (*)(uint32_t, void (*)(void), volatile uint32_t *))0xfe488703)
#endif

/* The USB dispatcher serializes acquire, release and idle polling. Canon
 * writes the result slots through a heap-resident callback. Keep both slots
 * reserved until the final acknowledgement, even across a user timeout. */
static enum { SRM_IDLE, SRM_WAITING, SRM_HELD, SRM_RELEASING } probe_srm_state;
static volatile uint32_t *probe_srm_slots;
static void (*probe_srm_callback)(void);

static inline void probe_start_release(void)
{
    volatile uint32_t *slots = probe_srm_slots;
    slots[2] = slots[3] = 0xffffffffu;
    probe_srm_state = SRM_RELEASING;
    PROBE_SRM_RELEASE(slots[0], probe_srm_callback, &slots[2]);
}

void rawprobe_poll(void)
{
    if (probe_srm_state == SRM_WAITING && probe_srm_slots[0] != 0xffffffffu)
    {
        if (probe_srm_slots[0]) probe_start_release();
        else probe_srm_state = SRM_IDLE;
    }
    if (probe_srm_state == SRM_RELEASING && probe_srm_slots[2] != 0xffffffffu)
        probe_srm_state = SRM_IDLE;
}

int rawprobe_can_unload(void)
{
    return probe_srm_state == SRM_IDLE;
}

static inline void probe_release_srm(void)
{
    probe_start_release();
    uint32_t start = get_ms_clock();
    while (probe_srm_slots[2] == 0xffffffffu && (uint32_t)get_ms_clock() - start < 1500)
        msleep(1);
    rawprobe_poll();
}

static inline int probe_acquire_srm(volatile uint32_t *slots, void (*callback)(void))
{
    rawprobe_poll();
    if (!rawprobe_can_unload()) return 0;
    probe_srm_slots = slots;
    probe_srm_callback = callback;
    probe_srm_state = SRM_WAITING;
    slots[0] = slots[1] = 0xffffffffu;
    uint32_t start = get_ms_clock();
    PROBE_SRM_REQUEST(callback, slots);
    while (slots[0] == 0xffffffffu && (uint32_t)get_ms_clock() - start < 1500)
        msleep(1);
    if ((uint32_t)get_ms_clock() - start >= 1500)
    {
        rawprobe_poll();
        return 0;
    }
    if (!slots[0])
    {
        probe_srm_state = SRM_IDLE;
        return 0;
    }
    probe_srm_state = SRM_HELD;
    if (slots[1] == 0x03458000) return 1;
    probe_release_srm();
    return 0;
}
