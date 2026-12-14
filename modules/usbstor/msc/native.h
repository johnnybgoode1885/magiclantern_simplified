/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Offline 5D4.133 configuration builder. No controller or card access. */
#ifndef ML_USBSTOR_NATIVE_H
#define ML_USBSTOR_NATIVE_H
#include <stdint.h>
#include <string.h>

/* Validate the complete input before touching output. Only the five
 * verified PTP configuration layouts are supported. In-place is OK. */
static inline unsigned msc_config(const uint8_t *src, unsigned n,
                                  uint8_t *out, unsigned capacity)
{
    if (!src || !out || (n != 39 && n != 57)) return 0;
    int ss = n == 57;
    unsigned size = ss ? 44 : 32;
    if (capacity < size || (src[1] != 2 && (ss || src[1] != 7))) return 0;
    int fs = !ss && src[22] == 64;
    uint8_t lo = fs ? 64 : 0, hi = ss ? 4 : fs ? 0 : 2;
    const uint8_t header[] = {9,src[1],n,0,1,1,0,192,1, 9,4,0,0,3,6,1,1,0};
    const uint8_t in[] = {7,5,129,2,lo,hi,0, 6,48,7,0,0,0};
    const uint8_t bulk_out[] = {7,5,2,2,lo,hi,0, 6,48,15,0,0,0};
    const uint8_t irq[] = {7,5,131,3,8,0,fs ? 32 : 10, 6,48,0,0,8,0};
    unsigned stride = ss ? 13 : 7;
    if (memcmp(src,header,18) || memcmp(src+18,in,stride) ||
        memcmp(src+18+stride,bulk_out,stride) || memcmp(src+size,irq,stride))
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
