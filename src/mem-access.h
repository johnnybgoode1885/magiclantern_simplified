#ifndef ML_MEM_ACCESS_H
#define ML_MEM_ACCESS_H

#include <stdint.h>

/* Dynamic word addresses must be checked before forming a typed pointer.
 * The caller must also establish that the address is mapped. */
static inline volatile uint32_t *mem_aligned_word(uintptr_t address)
{
    return address & 3u ? (volatile uint32_t *)0 : (volatile uint32_t *)address;
}

#if defined(CONFIG_5D4) || defined(ML_STRICT_MEM)
extern void mem_alignment_unproved(void)
    __attribute__((error("MEM requires a proven aligned word address; check dynamic addresses before access")));
#endif

static inline __attribute__((always_inline)) volatile uint32_t *mem_word_pointer(uintptr_t address)
{
    if (address & 3u)
    {
#if defined(CONFIG_5D4) || defined(ML_STRICT_MEM)
        mem_alignment_unproved();
#else
        __builtin_trap();
#endif
    }
    return (volatile uint32_t *)address;
}

/* Keep aligned literals usable as address constants, including &MEM(addr).
 * The constant branch diagnoses misalignment even in unoptimized builds. */
#define MEM(x) (*((__builtin_constant_p((uintptr_t)(x)) && !((uintptr_t)(x) & 3u)) ? \
    (volatile uint32_t *)((uintptr_t)(x) + 0 * sizeof(char[ \
        (__builtin_constant_p((uintptr_t)(x)) && ((uintptr_t)(x) & 3u)) ? -1 : 1])) : \
    mem_word_pointer((uintptr_t)(x))))

#endif
