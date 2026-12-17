#ifndef MF_BRACKET_H
#define MF_BRACKET_H

/* Asintes shoot.c HDR preview. Canon Tv increases by eight per stop.
 * Keep both ends symmetric and reject a pair if either is unreachable. */
struct bracket_pair { int dark, bright; };

static inline struct bracket_pair bracket_targets(int base, int ev)
{
    if (ev < 1 || ev > 6 || base < 16 + 8*ev || base > 160 - 8*ev)
        return (struct bracket_pair){0};
    return (struct bracket_pair){base + 8*ev, base - 8*ev};
}
#endif
