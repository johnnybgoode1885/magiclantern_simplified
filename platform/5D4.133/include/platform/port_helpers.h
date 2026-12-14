#ifndef ML_5D4_PORT_HELPERS_H
#define ML_5D4_PORT_HELPERS_H
#include <stdint.h>

/* init.c points first_task at DryOS slot one. The upper half of a
 * full ID identifies the generation of the task occupying the slot. */
static inline int task_5d4_index(uint32_t id, unsigned count)
{
    unsigned slot = id & 0xffff;
    return slot && slot <= count ? (int)slot - 1 : -1;
}

static inline int task_5d4_matches(uint32_t id, uint32_t current, int exact)
{
    return (id & 0xffff) == (current & 0xffff) &&
           (!exact || !(id >> 16) || id == current);
}

/* FE4E6588 consumes address/value pairs and returns the count.
 * Its assert at FE4E65B6 fires on the 501st pair. Only the native
 * TG/HEAD register ranges used by the 5D4 list callers are supported.
 * Input must remain stable and terminated for the duration of the call. */
static inline int engio_5d4_count(const uint32_t *pairs)
{
    if (!pairs || ((uintptr_t)pairs & 3)) return -1;
    for (int i = 0; i <= 500; i++)
    {
        uint32_t reg = pairs[2*i];
        if (reg == 0xffffffffu) return i;
        if ((reg & 0xffffe003u) != 0xd0006000u) return -1;
    }
    return -1;
}

/* Capture #20 has 0x56 significant bytes including the 4-byte MPU
 * header. PropMgr delivers 82. GUI_SetCfnButtonSwap submits 84. */
static inline int af_5d4_choice(const uint8_t *data, unsigned length)
{
    return data && (length == 82 || length == 84) && data[10] <= 2 ? data[10] : -1;
}

/* Standalone lists at FEB5EDE8/EE10/EE20, FEE2DE68/DE90 and
 * RAM 12FE4. Do not split grouped line timing and commit sequences. */
static inline int engio_5d4_single(uint32_t reg, uint32_t value)
{
    switch (reg)
    {
        case 0xd0007000:
        case 0xd0007008: return value == 1;
        case 0xd0007048:
        case 0xd000705c:
        case 0xd0007134:
        case 0xd0007148: return value == 4;
        default: return 0;
    }
}

/* The ML partition_table fields follow the little-endian MBR byte layout.
 * In particular the two packed sector/cylinder pairs remain intact. */
struct partition_table
{
    uint8_t state, start_head;
    uint16_t start_cylinder_sector;
    uint8_t type, end_head;
    uint16_t end_cylinder_sector;
    uint32_t sectors_before_partition, sectors_in_partition;
} __attribute__((aligned, packed));

static inline void partition_5d4_decode(const void *entry, struct partition_table *out)
{
    /* Offset 446 is only halfword aligned. Copy the 16 disk bytes,
     * independent of the ABI's trailing padding. */
    __builtin_memcpy(out, entry, 16);
}
#endif
