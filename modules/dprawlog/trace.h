#ifndef DPRAWLOG_TRACE_H
#define DPRAWLOG_TRACE_H

#include <stdint.h>

#define TRACE_MAX_LISTS 96
#define TRACE_MAX_WORDS 128
#define TRACE_MAGIC UINT32_C(0x314C5044) /* DPL1 */

struct trace_header {
    uint32_t magic, count, invalid, truncated, dropped;
    uint32_t still_cmos, still_ife, mode_ife;
};

struct trace_record {
    uint32_t bus, dpraw, address, ms, count, complete;
    uint32_t words[TRACE_MAX_WORDS];
};

static inline int trace_address_valid(uint32_t address)
{
    if (address & 3)
        return 0;
    return (address < 0x80000000 && (address & 0x3FFFFFFF) >= 0x4000) ||
           address >= 0xFC000000;
}

/* The Canon sender also stops at FFFFFFFF. Never read beyond that word. */
static inline int trace_copy(struct trace_record *record, const volatile uint32_t *source,
                             uint32_t readable_words)
{
    record->count = 0;
    record->complete = 0;
    while (record->count < readable_words && record->count < TRACE_MAX_WORDS) {
        uint32_t word = source[record->count];
        if (word == UINT32_MAX)
            return 1;
        record->words[record->count++] = word;
    }
    return 0;
}

/* The driver passes the address of the word immediately after the sentinel. */
static inline int trace_finished(const struct trace_record *record, uint32_t bus,
                                 uint32_t end)
{
    return bus == record->bus && end == record->address + 4 * (record->count + 1);
}

#endif
