#ifndef FHD_LJ_DECISIONS_H
#define FHD_LJ_DECISIONS_H

#include <stdint.h>

enum
{
    LJ_STOP_GIVE_KICK = 1,
    LJ_STOP_DISARM = 2,
    LJ_STOP_RELEASE_SRM = 4,
    LJ_STOP_START_ENCODE = 8,
    LJ_STOP_WAIT_MS = 500,
    LJ_NULL_HEADER_BYTES = 16,
};

static inline int lj_stop_ms_left(uint32_t started, uint32_t now)
{
    uint32_t elapsed = now - started;
    return elapsed < LJ_STOP_WAIT_MS ? LJ_STOP_WAIT_MS - (int)elapsed : 0;
}

static inline unsigned lj_stop_actions(int stop_returned)
{
    return stop_returned
        ? LJ_STOP_GIVE_KICK | LJ_STOP_DISARM | LJ_STOP_RELEASE_SRM | LJ_STOP_START_ENCODE
        : 0;
}

static inline uint32_t lj_torn_block_size(uint32_t torn, int64_t offset, int64_t seek_result)
{
    if (!torn || seek_result != offset)
        return 0;
    return torn < LJ_NULL_HEADER_BYTES ? LJ_NULL_HEADER_BYTES : torn;
}

static inline uint32_t lj_torn_written(uint32_t block_size, int header_written)
{
    return header_written == LJ_NULL_HEADER_BYTES ? block_size : 0;
}

/* DryOS semaphore handle: non-zero with bit 0 clear. Failure path at
 * FEF2A2A8 returns 5. */
static inline int lj_sem_handle_ok(uintptr_t handle)
{
    return handle != 0 && (handle & 1) == 0;
}

#endif
