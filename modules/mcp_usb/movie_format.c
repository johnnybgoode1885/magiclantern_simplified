#include "mcp_priv.h"

enum { SIZE_FHD = 0, SIZE_4K = 3, COMP_ALL_I = 1, COMP_IPB = 3, COMP_MJPEG = 4 };

/* MOV rows of the 5D4 1.3.3 movie-size table (FE5F5452 indices 5-8 and
 * 11-22). GOP is the value FE5CF2F0 computes for word 3. HD, MP4, IPB Light,
 * HDR, time-lapse and other special modes are left out until verified. */
static const struct {
    const char *name;
    uint16_t rate;
    uint8_t size, compression, gop, pal;
} formats[] = {
    {"4k-29.97-mjpeg", 2997, SIZE_4K, COMP_MJPEG, 1, 0},
    {"4k-25-mjpeg", 2500, SIZE_4K, COMP_MJPEG, 1, 1},
    {"4k-24-mjpeg", 2400, SIZE_4K, COMP_MJPEG, 1, 2},
    {"4k-23.98-mjpeg", 2398, SIZE_4K, COMP_MJPEG, 1, 0},
    {"fhd-59.94-all-i", 5994, SIZE_FHD, COMP_ALL_I, 1, 0},
    {"fhd-59.94-ipb", 5994, SIZE_FHD, COMP_IPB, 30, 0},
    {"fhd-50-all-i", 5000, SIZE_FHD, COMP_ALL_I, 1, 1},
    {"fhd-50-ipb", 5000, SIZE_FHD, COMP_IPB, 24, 1},
    {"fhd-29.97-all-i", 2997, SIZE_FHD, COMP_ALL_I, 1, 0},
    {"fhd-29.97-ipb", 2997, SIZE_FHD, COMP_IPB, 15, 0},
    {"fhd-25-all-i", 2500, SIZE_FHD, COMP_ALL_I, 1, 1},
    {"fhd-25-ipb", 2500, SIZE_FHD, COMP_IPB, 12, 1},
    {"fhd-24-all-i", 2400, SIZE_FHD, COMP_ALL_I, 1, 2},
    {"fhd-24-ipb", 2400, SIZE_FHD, COMP_IPB, 12, 2},
    {"fhd-23.98-all-i", 2398, SIZE_FHD, COMP_ALL_I, 1, 0},
    {"fhd-23.98-ipb", 2398, SIZE_FHD, COMP_IPB, 12, 0},
};

#define FORMAT_COUNT ((int)(sizeof(formats) / sizeof(formats[0])))

static int plain_mov(const uint32_t *b)
{
    return b[0] == 0 && b[4] == 0 && b[6] == 0 && b[7] == 0;
}

static int format_of(const uint32_t *b)
{
    int i;
    if (!plain_mov(b)) return -1;
    for (i = 0; i < FORMAT_COUNT; i++)
        if (b[1] == formats[i].size && b[2] == formats[i].rate &&
            b[3] == formats[i].gop && b[5] == formats[i].compression) return i;
    return -1;
}

/* pal is 1 for PAL and 0 for NTSC. The current block must be a listed format
 * of the same video system. Canon enables 24.00p with a separate menu setting,
 * so 24.00p rows are reachable only from another 24.00p row. */
int mcp_movie_format_apply(const char *name, const uint32_t current[MCP_MOVIE_WORDS],
                           int pal, uint32_t next[MCP_MOVIE_WORDS])
{
    int i, w, from;
    if (!name || !current || !next || (pal != 0 && pal != 1)) return -1;
    from = format_of(current);
    if (from < 0 || (formats[from].pal != 2 && formats[from].pal != pal)) return -1;
    for (i = 0; i < FORMAT_COUNT; i++) {
        if (strcmp(name, formats[i].name) != 0) continue;
        if (formats[i].pal != 2 && formats[i].pal != pal) return -1;
        if ((formats[i].pal == 2) != (formats[from].pal == 2)) return -1;
        for (w = 0; w < MCP_MOVIE_WORDS; w++) next[w] = current[w];
        next[1] = formats[i].size;
        next[2] = formats[i].rate;
        next[3] = formats[i].gop;
        next[5] = formats[i].compression;
        return 0;
    }
    return -1;
}

/* Unlisted blocks are reported as raw words so state outside the table stays visible. */
int mcp_movie_format_name(const uint32_t block[MCP_MOVIE_WORDS], char *out, int cap)
{
    mcp_out o;
    int i;
    if (!block || !out || cap < 40) return -1;
    i = format_of(block);
    if (i >= 0) {
        strncpy(out, formats[i].name, (size_t)cap - 1);
        out[cap - 1] = 0;
        return 0;
    }
    for (i = 0; i < MCP_MOVIE_WORDS; i++)
        if (block[i] > (i == 2 ? 99999u : 999u)) return -1;
    mcp_out_init(&o, out, cap);
    mcp_puts(&o, "raw:");
    for (i = 0; i < MCP_MOVIE_WORDS; i++) {
        if (i) mcp_putc(&o, ',');
        mcp_put_i32(&o, (int32_t)block[i]);
    }
    return out[0] ? 0 : -1;
}

int mcp_on_off(const char *value)
{
    if (strcmp(value, "on") == 0) return 1;
    return strcmp(value, "off") == 0 ? 0 : -1;
}

int mcp_movie_is_hfr(const uint32_t block[MCP_MOVIE_WORDS])
{
    return block[2] == 10000 || block[2] == 11988;
}
