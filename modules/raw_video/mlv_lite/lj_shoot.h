/* Extra LJ92 output areas from one Canon shoot suite. Never combine
 * adjacent chunks or borrow memory just because it appears free. */
#ifndef LJ_SHOOT_H
#define LJ_SHOOT_H

#define LJ_SHOOT_CHUNKS 28
#define LJ_SHOOT_RESERVE (64u << 20)
#define LJ_SHOOT_MAX_MIB 512
#define LJ_SHOOT_MAX_MODE 5

/* Max is opt-in. Keep the exmem probe's backup size in the general
 * pool and budget one 16 KiB allocation unit per possible chunk.
 * Never run the probing allocator in the recording startup path. */
static inline uint32_t lj_shoot_reserve(int mode, uint32_t requested)
{
    return mode == LJ_SHOOT_MAX_MODE && requested > (256u << 20) ? (4u << 20) : LJ_SHOOT_RESERVE;
}

static inline uint32_t lj_shoot_request(uint32_t available, int mode)
{
    if (mode < 1 || mode > LJ_SHOOT_MAX_MODE || available > 0x40000000u ||
        available <= LJ_SHOOT_RESERVE) return 0;
    if (mode == LJ_SHOOT_MAX_MODE)
    {
        /* On a busy pool use the normal policy. Reducing the reserve
         * only helps when we can go beyond 256 MiB. */
        if (available >= (256u << 20) + LJ_SHOOT_RESERVE)
        {
            uint32_t limit = LJ_SHOOT_MAX_MIB << 20;
            uint32_t spare = available - lj_shoot_reserve(mode, limit) - LJ_SHOOT_CHUNKS * 16384u;
            spare &= ~((1u << 20) - 1);
            return spare < limit ? spare : limit;
        }
        mode = 3;
    }
    uint32_t limit = mode == 4 ? (384u << 20) : (64u << 20) << (mode - 1);
    uint32_t spare = (available - LJ_SHOOT_RESERVE) & ~(uint32_t)((32u << 20) - 1);
    return spare < limit ? spare : limit;
}

/* Validate the complete list before publishing any areas. The leading
 * SRM entries cover the entire original grants, including capture slots.
 * Keep even short chunks in the overlap check until the second pass. */
static int lj_shoot_layout(const struct memSuite *suite, uint32_t requested,
    const volatile uint32_t slots[][2], unsigned count,
    uint32_t *start, uint32_t *end)
{
    if (!suite || !requested || suite->size <= 0 || (uint32_t)suite->size != requested ||
        suite->num_chunks < 1 || suite->num_chunks > LJ_SHOOT_CHUNKS ||
        !lj_shoot_signature(suite->signature, "MemSuite")) return 0;
    const void *head = &suite->last_chunk, *prev = head, *link = suite->first_chunk;
    uint32_t left = requested;
    for (int i = 0; i < suite->num_chunks; i++)
    {
        if (link == head || !lj_shoot_link(link)) return 0;
        const struct memChunk *chunk = (const struct memChunk *)
            ((uintptr_t)link - __builtin_offsetof(struct memChunk, prev));
        if (chunk->prev != prev || chunk->mem_type != 0 ||
            !lj_shoot_signature(chunk->signature, "MemChunk") ||
            chunk->size <= 0 || (uint32_t)chunk->size > left) return 0;
        uint32_t a = (uint32_t)(uintptr_t)chunk->memory_address;
        uint32_t size = chunk->size;
        if (!(a & 0x40000000u) || !srm_valid_ram(a, size)) return 0;
        for (unsigned j = 0; j < count; j++)
        {
            uint32_t b = slots[j][0] | 0x40000000u;
            if (a < b + slots[j][1] && b < a + size) return 0;
        }
        for (int j = 0; j < i; j++)
            if (a < end[j] && start[j] < a + size) return 0;
        start[i] = a;
        end[i] = a + size;
        left -= size;
        prev = link;
        link = chunk->next;
    }
    if (left || link != head || prev != suite->last_chunk) return 0;

    int used = 0;
    for (int i = 0; i < suite->num_chunks; i++)
    {
        uint32_t lo = (start[i] + LJ_ALIGN-1) & ~(LJ_ALIGN-1);
        uint32_t hi = end[i] & ~(LJ_ALIGN-1);
        if (hi < lo + LJ_ALIGN + LJ_OUTMAX) continue;
        start[used] = lo;
        end[used++] = hi;
    }
    return used;
}
#endif
