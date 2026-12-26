#ifndef HDRPLUS_ROOM_H
#define HDRPLUS_ROOM_H

/* Room for two or four shots of a halfword a sample in Canon's photo memory, 66 MB
 * each. Canon lends it in blocks of 0x345fc00 bytes, each as two chunks. The
 * blocks touch, so a shot can go on in the next one. Canon's allocator keeps
 * its notes between the chunks. They stay as they are at all times: all of
 * them fall between two rows of a shot. */
enum
{
    ROOM_CHUNKS = 32, ROOM_NOTES = 24, ROOM_SHOTS = 4,
    ROOM_FOUR = 424 << 20, ROOM_TWO = 320 << 20,    /* of about 450 MB. More than there is must not be asked for */
    ROOM_ROW = 6880 * 2, ROOM_ROWS = 4544,      /* bytes, and rows of a shot */
    ROOM_LEAST = 7304, ROOM_WIDEST = 7384,      /* samples from row to row. Less leaves no gap for all
                                                 * notes, with more the decoder would jump too far */
    ROOM_BEST = 7372,                   /* with this a shot can also begin in the first chunk of a block,
                                         * so that four fit into 424 MB */
    ROOM_SPLIT = 0x10,                  /* between the two chunks of a block, all note */
    ROOM_TAIL = 0x3bf0,                 /* from one block to the next. Notes are in the */
    ROOM_FIRST = 0x10, ROOM_LAST = 0x80,        /* first and the last bytes of it */
};

struct room
{
    struct memSuite *suite;
    struct { uint32_t from, to; } chunk[ROOM_CHUNKS];   /* free of it, by address, cached */
    uint32_t next[ROOM_CHUNKS];         /* chunk, if a shot can go on there */
    unsigned chunks, pitch;             /* samples, 0: no room */
    uint32_t shot[ROOM_SHOTS];
    struct { uint32_t at, bytes, copy[ROOM_LAST / 4]; } note[ROOM_NOTES];
    unsigned notes;
};
static unsigned room_step;              /* how far it came, for the log */

static uint8_t *room_shot(const struct room *r, unsigned i) { return (uint8_t *)(uintptr_t)r->shot[i]; }

/* Whether n bytes from note on fall between rows of a shot at at */
static int room_between(uint32_t note, uint32_t n, uint32_t at, uint32_t row)
{
    const uint32_t into = (note - at) % row;
    return into >= ROOM_ROW && into + n <= row;
}

/* The first place for a shot in chunk i, behind after, that spares all notes */
static uint32_t room_place(const struct room *r, unsigned i, uint32_t after, unsigned pitch)
{
    const uint32_t row = pitch * 2, bytes = (ROOM_ROWS - 1) * row + ROOM_ROW;
    const uint32_t first = ((r->chunk[i].from > after ? r->chunk[i].from : after) + 15) & ~15u;
    for (uint32_t at = first; at < r->chunk[i].to && at - first < row; at += 16)
    {
        unsigned n = i;
        for (; at + bytes > r->chunk[n].to && r->next[n]; n++)
        {
            const uint32_t from = r->chunk[n].to, to = r->next[n], all = to - from == ROOM_SPLIT;
            if (!room_between(from, ROOM_FIRST, at, row) || (!all && !room_between(to - ROOM_LAST, ROOM_LAST, at, row))) break;
        }
        if (at + bytes <= r->chunk[n].to) return at;
    }
    return 0;
}

static int room_note(struct room *r, uint32_t at, uint32_t bytes)
{
    if (r->notes == ROOM_NOTES) return 0;
    for (unsigned i = 0; i < bytes / 4; i++) r->note[r->notes].copy[i] = CHIP_AT(UNCACHEABLE(at + 4 * i));
    r->note[r->notes].at = at;
    r->note[r->notes++].bytes = bytes;
    return 1;
}

/* Remembers the notes in the middle of a shot. */
static int room_notes(struct room *r, uint32_t at, uint32_t end)
{
    for (unsigned n = 0; n < r->chunks; n++)
    {
        const uint32_t from = r->chunk[n].to, to = r->next[n];
        if (!to || from < at || from >= end) continue;
        if (!room_note(r, from, ROOM_FIRST) || (to - from != ROOM_SPLIT && !room_note(r, to - ROOM_LAST, ROOM_LAST))) return 0;
    }
    return 1;
}

/* Whether Canon's notes are as they were. If not they are put back. */
static int room_whole(const struct room *r)
{
    int same = 1;
    for (unsigned k = 0; k < r->notes; k++)
        for (unsigned i = 0; i < r->note[k].bytes / 4; i++)
        {
            const uint32_t at = (uint32_t)UNCACHEABLE(r->note[k].at + 4 * i);
            if (CHIP_AT(at) == r->note[k].copy[i]) continue;
            CHIP_AT(at) = r->note[k].copy[i];
            same = 0;
        }
    if (!same) room_step = 9;
    return same;
}

/* Takes the photo memory and finds places for that many shots. */
static int room_take(struct room *r, unsigned shots)
{
    memset(r, 0, sizeof(*r));
    room_step = 1;
    if (!(r->suite = shoot_malloc_suite(shots > 2 ? ROOM_FOUR : ROOM_TWO))) return 0;
    for (struct memChunk *c = GetFirstChunkFromSuite(r->suite); c; c = GetNextMemoryChunk(r->suite, c))
    {
        const uint32_t from = (uint32_t)CACHEABLE(GetMemoryAddressOfMemoryChunk(c)), to = from + GetSizeOfMemoryChunk(c);
        if (r->chunks == ROOM_CHUNKS) return 0;
        unsigned n = r->chunks++;
        for (; n && r->chunk[n - 1].from > from; n--) r->chunk[n] = r->chunk[n - 1];
        r->chunk[n].from = from;
        r->chunk[n].to = to;
    }
    room_step = 2;
    for (unsigned n = 0; n + 1 < r->chunks; n++)
    {
        const uint32_t apart = r->chunk[n + 1].from - r->chunk[n].to;
        r->next[n] = apart == ROOM_SPLIT || apart == ROOM_TAIL ? r->chunk[n + 1].from : 0;
    }
    const unsigned most = (ROOM_WIDEST - ROOM_LEAST) / 4;
    for (unsigned n = shots > 2 ? 0 : 1; n <= most + 1; n++)
    {
        const unsigned pitch = n ? ROOM_LEAST + 4 * (n - 1) : ROOM_BEST;
        if (pitch % 512 == 0) continue;         /* rows would push each other out of the cache */
        const uint32_t bytes = (ROOM_ROWS - 1) * pitch * 2 + ROOM_ROW;
        unsigned found = 0;
        for (unsigned i = 0; i < r->chunks && found < shots; i++)
        {
            /* Several may begin in the same chunk. */
            while (found < shots && (r->shot[found] = room_place(r, i, found ? r->shot[found - 1] + bytes : 0, pitch))) found++;
        }
        if (found < shots) continue;
        room_step = 3;
        /* What the shots leave, for the sum */
        for (unsigned s = 0; s < shots; s++)
        {
            if (!room_notes(r, r->shot[s], r->shot[s] + bytes)) return 0;
        }
        for (unsigned s = 0; s < shots; s++)
        {
            const uint32_t at = r->shot[s], end = at + bytes;
            for (unsigned n = 0; n < r->chunks; n++)
            {
                if (r->chunk[n].to <= at || r->chunk[n].from >= end) continue;
                if (r->chunk[n].from >= at) r->chunk[n].from = r->chunk[n].to < end ? r->chunk[n].to : end;
                else r->chunk[n].to = at;
            }
        }
        r->pitch = pitch;
        room_step = 4;
        return 1;
    }
    return 0;
}

/* A piece of the rest, at a cache line */
static void *room_piece(struct room *r, uint32_t bytes)
{
    for (unsigned n = 0; n < r->chunks; n++)
    {
        const uint32_t at = (r->chunk[n].from + 31) & ~31u;
        if (at + bytes > r->chunk[n].to) continue;
        r->chunk[n].from = (at + bytes + 31) & ~31u;
        return (void *)(uintptr_t)at;
    }
    return NULL;
}

/* Gives all back as it was. Nothing of it may be in the cache. */
static void room_give(struct room *r)
{
    room_whole(r);
    r->notes = 0;
    if (r->suite) shoot_free_suite(r->suite);
    r->suite = NULL;
    r->pitch = 0;
}

#endif
