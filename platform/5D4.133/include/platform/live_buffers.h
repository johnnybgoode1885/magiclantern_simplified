#ifndef ML_5D4_LIVE_BUFFERS_H
#define ML_5D4_LIVE_BUFFERS_H
#include <stdint.h>

#ifndef READ_5D4
#define READ_5D4(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif

/* FE3B9834 loads ComMgr through FE3B9C34. FE3B9A76 tags its
 * allocation. FE3CD744 stores OLC focusstatus and FE3CD798
 * accepts focusinfo only for status 1. Never cache this pointer. */
static inline int focus_5d4_locked(void)
{
    uint32_t mgr = READ_5D4(0x6668);
    return !(mgr & 3) && mgr >= 0x10000 && mgr <= 0x3fffffff - 0x6d60 &&
           READ_5D4(mgr) == 0xfe3b9c48 &&
           READ_5D4(mgr + 0xfa0) == 1 && READ_5D4(0x6668) == mgr;
}

/* Canon's per-frame timing state. FE5A4BE2 selects the line length
 * by head mode. FE5A49B2 updates VSize, including the lip-sync dither.
 * These are Canon settings. Direct register overrides can bypass them. */
static inline int timing_5d4_read(unsigned *clocks, unsigned *lines)
{
    static const unsigned short ticks[] = {1210, 1768, 1444, 1444, 1210, 1210, 900, 900};
    unsigned head = READ_5D4(0x21a54);
    unsigned line = READ_5D4(0x47bf4);
    unsigned base = READ_5D4(0x47bf0);
    unsigned frame = READ_5D4(0x12f74);
    if (head >= sizeof ticks / sizeof ticks[0] || line != ticks[head] ||
        base < 2 || frame < base || frame > 0x4000 || frame - base > 1 ||
        READ_5D4(0x21a54) != head || READ_5D4(0x47bf4) != line ||
        READ_5D4(0x47bf0) != base)
        return 0;
    *clocks = line;
    *lines = frame;
    return 1;
}

/* Imac1, completed descriptor at +0x50 (FE236026). Only the internal
 * idle 25p layouts captured by the webcam probes are supported. */
static inline uint32_t imac_5d4_completed(unsigned resolution)
{
    const unsigned node = 0x3c8e4, d = node + 0x50;
    unsigned canvas = resolution == 0 ? 600 : resolution == 3 ? 475 : 0;
    if (!canvas || READ_5D4(node) != 0x43414d49 ||
        READ_5D4(node+4) != 0x07000001 || READ_5D4(node+8) != 0x26a6c ||
        READ_5D4(node+12) != 13 || READ_5D4(d) != 0x5652414d ||
        READ_5D4(d+12) != 0x08040200 || READ_5D4(d+16) != 928 ||
        READ_5D4(d+20) != canvas || READ_5D4(d+28) != d)
        return 0;
    uint32_t addr = READ_5D4(d+4);
    return addr == 0x41678800 || addr == 0x417a4800 || addr == 0x418d0800 ? addr : 0;
}

struct movie_5d4_stats {
    uint32_t frames;
    uint64_t bytes;
    unsigned usage, file_index;
};

/* FE3B421E installs mvrEncodeCBR and its context. Check ownership
 * before and after reading. Only accept the low RAM heap and its alias. */
static inline int movie_5d4_heap(uint32_t addr)
{
    addr &= ~0x40000000u;
    return !(addr & 3) && addr >= 0x100000 && addr <= 0x0fffd000;
}

/* FE20C4AE and FE20C6AC select three single-pair lists by mode.
 * Accept only the currently installed table entries, with the same
 * value Canon selected. A transition can leave mixed descriptors. */
static inline int raw_mode_5d4_pair(uint32_t reg, uint32_t value)
{
    if (reg != 0xd0037a70 && reg != 0xd00375b4 && reg != 0xd0037b8c) return 0;
    uint32_t descriptor = READ_5D4(0x1367c);
    uint32_t mode = READ_5D4(0x13710);
    unsigned index = mode & 0xffff;
    if (!movie_5d4_heap(descriptor) || index >= 9 || (mode >> 16) > 1) return 0;
    static const uint32_t tables[] = {0xfee31494, 0xfee3108c, 0xfee319ac};
    int matched = 0;
    for (unsigned i = 0; i < 3; i++)
    {
        uint32_t entry = tables[i] + 16 * index;
        if (READ_5D4(descriptor + 116 + 24*i) != entry) return 0;
        if (READ_5D4(entry) == reg && READ_5D4(entry+4) == value &&
            READ_5D4(entry+8) == 0xffffffff) matched = 1;
    }
    return matched && READ_5D4(0x13710) == mode && READ_5D4(0x1367c) == descriptor;
}

static inline int movie_5d4_read(struct movie_5d4_stats *out)
{
    uint32_t encoder = READ_5D4(0xef28);
    if (!movie_5d4_heap(encoder) || READ_5D4(encoder+0x1a0) != 0xfe5e121b)
        return 0;
    uint32_t m = READ_5D4(encoder+0x1a4);
    if (!movie_5d4_heap(m)) return 0;
    /* FE5E232E adds the completed write to this file's 64-bit size.
     * 0x1028..0x1fc7 has room for 500 entries at most. */
    uint32_t index = READ_5D4(m+0x80);
    if (index >= 500) return 0;
    uint32_t size = m + 0x1028 + 8 * index;
    uint32_t high = READ_5D4(size+4);
    uint32_t low = READ_5D4(size);
    uint32_t frames = READ_5D4(m+0x20f0); /* FE5E477E, WriteFrameCount */
    /* FE5E4104 mvrCalcBufferUsage, without calling the logging routine. */
    uint32_t usage = 100;
    if (READ_5D4(m+0x2494) != 1)
    {
        uint32_t frame = READ_5D4(m+0x2498), other = READ_5D4(m+0x249c);
        uint32_t sound = READ_5D4(m+0x21d4) - READ_5D4(m+0x21e0);
        if (frame > 100 || other > 100 || sound > 10) return 0;
        usage = frame > other ? frame : other;
        if (sound * 10 > usage) usage = sound * 10;
    }
    if (READ_5D4(size+4) != high || READ_5D4(m+0x80) != index ||
        READ_5D4(0xef28) != encoder || READ_5D4(encoder+0x1a0) != 0xfe5e121b ||
        READ_5D4(encoder+0x1a4) != m)
        return 0;
    *out = (struct movie_5d4_stats){ frames, ((uint64_t)high << 32) | low, usage, index };
    return 1;
}
#endif
