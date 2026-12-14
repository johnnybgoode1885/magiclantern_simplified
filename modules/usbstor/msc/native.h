/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Offline 5D4.133 configuration builder. No controller or card access. */
#ifndef ML_USBSTOR_NATIVE_H
#define ML_USBSTOR_NATIVE_H
#include <stdint.h>
#include <string.h>
#include "../../../src/rom_guard_5d4.h"

#ifndef MSC_SS_SUM
#define MSC_SS_SUM 0xc1b8bf7fu
#endif

/* Validate the complete input before touching output. Only the five
 * verified PTP configuration layouts are supported. In-place is OK. */
static inline unsigned msc_config(const uint8_t *src, unsigned n,
                                  uint8_t *out, unsigned capacity)
{
    if (!src || !out || (n != 39 && n != 57)) return 0;
    int ss = n == 57;
    unsigned size = ss ? 44 : 32;
    if (capacity < size || (src[1] != 2 && (ss || src[1] != 7))) return 0;
    /* Full, high and super speed, including other-speed descriptors. */
    uint32_t sum = ml5d4_fingerprint(src,n);
    if (ss ? sum != MSC_SS_SUM :
        (sum != 0xa4b21c13u && sum != 0x4975184du &&
         sum != 0x780a943au && sum != 0x5d1fbafcu))
        return 0;
    memmove(out,src,size);
    out[2] = size;
    out[13] = 2;
    out[14] = 8;
    out[15] = 6;
    out[16] = 0x50;
    return size;
}
#endif
