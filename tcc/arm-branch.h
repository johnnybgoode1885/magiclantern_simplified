#ifndef TCC_ARM_BRANCH_H
#define TCC_ARM_BRANCH_H

/* ARM REL relocations. Based on EOS R d993c2e11: range applies even
 * when BLX is available. Keep symbol bit 0 for interworking only.
 * Use unsigned address arithmetic so wrapping across zero is defined. */
static inline uint32_t arm_branch_target(uint32_t instruction, uint32_t symbol)
{
    uint32_t offset = (instruction & 0xffffffu) << 2;
    if (offset & 0x02000000u) offset |= 0xfc000000u;
    if ((instruction >> 28) == 15) offset |= (instruction >> 23) & 2u;
    return symbol + offset + 8u;
}

/* Return zero if a jump-table entry is needed. Preserve the condition
 * on conditional BL (there is no conditional immediate BLX). */
static inline int arm_branch_encode(uint32_t *word, uint32_t place,
                                    uint32_t target, int allow_blx)
{
    uint32_t delta = (target & ~1u) - (place + 8u);
    uint32_t opcode = *word & 0xff000000u;
    if (delta + 0x02000000u >= 0x04000000u) return 0;
    if ((opcode >> 28) == 15) opcode = 0xeb000000u;
    if (target & 1u) {
        if (!allow_blx || opcode != 0xeb000000u) return 0;
        /* BLX H is instruction bit 24, from displacement bit 1. */
        opcode = 0xfa000000u | ((delta & 2u) << 23);
    } else if (delta & 3u) {
        return 0;
    }
    *word = opcode | ((delta >> 2) & 0xffffffu);
    return 1;
}
#endif
