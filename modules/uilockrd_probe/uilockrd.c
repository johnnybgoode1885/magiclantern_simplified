#include "dryos.h"
#include "propvalues.h"
const uint32_t rawprobe_abi = 1;
extern int gui_state;
/* ChangeMode trampoline — CAMERA_ERR used FE171978(2). */
static void (*const fe171978)(uint32_t) = (void (*)(uint32_t))0xfe171979;
static volatile uint32_t phase, g_before, g_after, mode_req;

static void fix_task(void *unused)
{
    (void)unused;
    g_before = gui_state;
    /* Only ChangeMode(0). No SetGUIMode, no request clear. */
    fe171978(0);
    msleep(100);
    g_after = gui_state;
    mode_req = (*(volatile uint32_t *)0x6fc0) | ((*(volatile uint32_t *)0x6fc8) << 16);
    phase = 1;
}

void rawprobe_run(uint32_t result[4])
{
    if (!phase)
        task_create("gsfix", 0x1a, 0x2000, fix_task, 0);
    result[0] = phase;
    result[1] = phase ? g_before : (uint32_t)gui_state;
    result[2] = phase ? g_after : *(volatile uint32_t *)0x6fc0;
    result[3] = phase ? mode_req : *(volatile uint32_t *)0x6fc8;
}
