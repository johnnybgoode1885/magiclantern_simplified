/* blobdump: READ-ONLY. Returns the CMOS image blob at [0x12F64] (0x37DC bytes)
 * and the 30039 table at [0xED24+0x3C] (4 KiB), 16 bytes per row.
 * Row 0: header. Snapshot taken on the first call. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define CL 0x37E0
#define TL 0x1000
static uint8_t b[CL + TL] __attribute__((aligned(4)));
static unsigned cur; static uint32_t c0, t0;
void rawprobe_run(uint32_t r[4])
{
    if (cur > (CL + TL) / 16) cur = 0;   /* v2: re-snapshot after a full pass */
    if (!cur)
    {
        c0 = *(volatile uint32_t *)0x12F64; t0 = *(volatile uint32_t *)(0xED24 + 0x3C);
        memcpy(b, (void *)c0, CL); memcpy(b + CL, (void *)t0, TL);
        r[0] = 0x424C4F42; r[1] = c0; r[2] = t0; r[3] = CL + TL; cur = 1; return;
    }
    unsigned o = (cur - 1) * 16; cur++;
    for (int i = 0; i < 4; i++) r[i] = o + 16 <= sizeof(b) ? ((uint32_t *)(b + o))[i] : 0;
}
