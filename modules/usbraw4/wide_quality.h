/* Offline control law, called once per complete frame before both jobs.
 * max_factor restricts the low-byte quantizers. Upper-byte tables stay at 1.
 * Oldest age is measured from reservation, not from the file write. */
#ifndef USBRAW4_WIDE_QUALITY_H
#define USBRAW4_WIDE_QUALITY_H
#include <stdint.h>
static inline uint32_t wj_factor(uint32_t max_factor,uint32_t pending_packets,
                                 uint32_t oldest_age_us)
{
    if (max_factor<1 || max_factor>4) return 0;
    if (!pending_packets) return 1;
    uint32_t level=1;
    if (pending_packets>2 || oldest_age_us>=75000) level=2;
    if (pending_packets>6 || oldest_age_us>=150000) level=3;
    if (pending_packets>12 || oldest_age_us>=250000) level=4;
    return level>max_factor?max_factor:level;
}
static inline uint32_t wj_delayed(uint32_t count,uint32_t age_us)
{
    return count && age_us>=200000 ? 2u:1u;
}
#endif
