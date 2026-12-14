#include "../../src/rom_guard_5d4.h"
#pragma once
#include <stdint.h>
#ifndef READ_WORD
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif

static int matches_rom(void)
{
    return ML5D4_CHECK(0xfe3e02dc, 0x9e0efb44u) && ML5D4_CHECK(0xfe4cbbe8, 0xb09c1f7du);
}

/* Fixed data only. No dereferencing live object pointers. */
static void host_sample(uint32_t data[12])
{
    data[0]=READ_WORD(0x9890); /* USB state */
    data[1]=READ_WORD(0xf990); /* USB30Hal initialized */
    data[2]=READ_WORD(0x9878); /* connection cache */
    data[3]=READ_WORD(0x45f8); /* startup USB HDD property */
    data[4]=READ_WORD(0x4c450)!=0; /* third device pointer present */
    data[5]=READ_WORD(0x4c44c)!=0; /* second device */
    data[6]=READ_WORD(0xf974); /* USB3 descriptor length */
    data[7]=READ_WORD(0xf92c); /* USB2 descriptor length */
    data[8]=READ_WORD(0x4c448)!=0; /* first device */
    data[9]=data[10]=0;
    data[11]=0;
#ifdef ACTIVE_MASKS
    /* Only in a host-initiated PTP transaction. Both mask words are
       read together by Canon's USB interrupt handler. No IRQ status,
       FIFO, secondary selector or clock/reset accesses. */
    if (data[1]==1 && data[0]<=2 && READ_WORD(0xf990)==1)
    {
        data[9]=READ_WORD(0xd6000004);
        data[10]=READ_WORD(0xd6000804);
        data[11]=1;
    }
#endif
}
