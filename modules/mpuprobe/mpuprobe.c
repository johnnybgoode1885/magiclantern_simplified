/* 5D4.133 MPU monitor read experiment. Reads ten bytes at known counter
 * address 0x1001, once per load. No MonWrite/MonCall/property setter.
 * This module changes RAM by loading and opens/closes the monitor; run only
 * after explicit camera authorization and with a verified idle camera. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

/* LOGS/ROM1.BIN, SHA256 f8c99d..., FE alias, Thumb entry +1. */
static int (*const mon_open)(void) = (int (*)(void))0xFE13933B;
static int (*const mon_close)(void) = (int (*)(void))0xFE13935B;
static int (*const mon_read)(uint32_t, uint32_t, uint32_t, void *) =
    (int (*)(uint32_t, uint32_t, uint32_t, void *))0xFE138DAF;
static int attempted;

void rawprobe_run(uint32_t result[4])
{
    result[0] = 0x4D50524F; /* MPRO */
    result[1] = 0xFFFFFFFF;
    result[2] = 0xFFFFFFFF;
    result[3] = 0;

    if (attempted || lv || RECORDING)
    {
        result[0] = 0x4D504E4F; /* MPNO */
        result[1] = (!!attempted) | ((!!lv) << 1) | ((!!RECORDING) << 2);
        return;
    }
    attempted = 1;

    uint8_t data[16] = {0};
    int opened = mon_open();
    result[1] = (uint32_t)opened;
    if (opened == 0)
    {
        result[2] = (uint32_t)mon_read(2, 0x1001, 10, data);
        result[3] = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
                    ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
        mon_close();
    }
}
