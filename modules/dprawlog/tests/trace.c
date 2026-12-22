#include <assert.h>
#include <stddef.h>
#include "../trace.h"

int main(void)
{
    assert(sizeof(struct trace_header) == 32);
    assert(offsetof(struct trace_record, words) == 24);
    assert(trace_address_valid(0x7E12307C));
    assert(trace_address_valid(0xFE4E25B8));
    assert(!trace_address_valid(0x7E12307E));
    assert(!trace_address_valid(0xC0000000));
    assert(!trace_address_valid(0x40000000));

    uint32_t words[TRACE_MAX_WORDS + 1] = {0x12345678, 0xabcdef01, UINT32_MAX};
    struct trace_record record = { .bus = 1, .address = 0x7E12307C };
    assert(trace_copy(&record, words, 3));
    assert(record.count == 2 && record.words[1] == words[1]);
    assert(trace_finished(&record, 1, record.address + 12));
    assert(!trace_finished(&record, 1, record.address + 8));
    assert(!trace_finished(&record, 2, record.address + 12));
    assert(!trace_copy(&record, words, 2));
    words[2] = 0;
    words[TRACE_MAX_WORDS] = UINT32_MAX;
    assert(!trace_copy(&record, words, TRACE_MAX_WORDS + 1));
    assert(record.count == TRACE_MAX_WORDS);
    return 0;
}
