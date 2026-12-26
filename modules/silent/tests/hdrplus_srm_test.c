/* Simulate a late SRM allocation when retrying with fewer buffers. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

static int icu_uilock;
enum { UILOCK_SHUTTER = 1 };
static struct { int job_state; } lens_info;
#define msleep(ms) ((void)0)
#define gui_uilock(mask) (icu_uilock = (mask))
#define SRM_AllocateMemoryResourceFor1stJob(cb, arg) assert(0)
#define SRM_FreeMemoryResourceFor1stJob(addr, cb, arg) give((uintptr_t)(addr), back)
static unsigned returned[3];
static void give(uintptr_t addr, volatile uint32_t *slot)
{
    assert(addr < 3 && !returned[addr]);
    returned[addr]++;
    slot[0] = 1;
}
#include "hdrplus_srm.h"

int main(void)
{
    srm_count = 2;
    srm_block[0][0] = 0;
    srm_block[1][0] = 1;
    srm_pending = 2;
    srm_block[2][0] = SRM_NONE;
    icu_uilock = srm_locked = 1;
    srm_give();
    srm_give();
    assert(!icu_uilock && !srm_count && returned[0] && returned[1] && !returned[2]);
    srm_block[2][0] = 2;
    srm_give();
    srm_give();
    assert(returned[2] && srm_pending < 0 && !srm_late);
    puts("Late SRM grant returned exactly once");
    return 0;
}
