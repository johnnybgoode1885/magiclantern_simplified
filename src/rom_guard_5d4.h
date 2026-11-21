#pragma once
#include <stdint.h>

/* Non-cryptographic compatibility check for 1.3.3. Compare a window at
 * the point of use without compiling the original instructions into ML.
 * Read individual bytes, since Thumb entry points need only halfword alignment. */
static __attribute__((unused)) uint32_t ml5d4_fingerprint(const volatile void *buffer, unsigned length)
{
    const volatile uint8_t *p = (const volatile uint8_t *)buffer;
    uint32_t sum = 2166136261u;
    while (length--) sum = (sum ^ *p++) * 16777619u;
    return sum;
}

#ifndef ML5D4_CHECK
#define ML5D4_CHECK(addr, expected) \
    (ml5d4_fingerprint((const volatile void *)(uintptr_t)(addr), 32) == (expected))
#endif
