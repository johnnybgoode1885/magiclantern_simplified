/* Decode one complete Canon 5D4 FHD SOF3 frame from stdin, emit packed
 * little-endian RAW14 on stdout. Limited to observed two-channel DC scans,
 * predictor 1, no restart intervals and no point transform. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define REQUIRE(expr) do { if (!(expr)) return __LINE__; } while (0)
#define LIMIT (6u * 1024u * 1024u)
#define MAX_WIDTH 2232
static uint8_t input[LIMIT + 1];
struct codebook {
    unsigned count[17], first[17], offset[17];
    uint8_t values[15];
};
static struct codebook dc[2];
static size_t pos, stop;
static uint32_t acc;
static unsigned available;

static unsigned be16(const uint8_t *p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

/* Return -1 on early end or a marker in the middle of entropy data. */
static int bits(unsigned count)
{
    while (available < count) {
        if (pos >= stop) return -1;
        unsigned byte = input[pos++];
        if (byte == 255 && (pos >= stop || input[pos++] != 0)) return -1;
        acc = (acc << 8) | byte;
        available += 8;
    }
    available -= count;
    return (int)((acc >> available) & ((1u << count) - 1));
}

static int category(const struct codebook *table)
{
    unsigned code = 0;
    for (unsigned len = 1; len <= 16; len++) {
        int b = bits(1);
        if (b < 0) return -1;
        code = (code << 1) | (unsigned)b;
        unsigned index = code - table->first[len];
        if (index < table->count[len]) return table->values[table->offset[len] + index];
    }
    return -1;
}

static int decode(unsigned width, unsigned height, int preview)
{
    size_t n = fread(input, 1, sizeof(input), stdin);
    REQUIRE(!ferror(stdin) && n <= LIMIT && n >= 100);
    REQUIRE(input[0] == 255 && input[1] == 216 && be16(input + n - 2) == 0xffd9);
    stop = n - 2;
    unsigned tables = 0, sof = 0, scan = 0;
    pos = 2;
    while (pos < 1024 && pos + 4 <= stop) {
        REQUIRE(input[pos] == 255);
        unsigned marker = input[pos + 1];
        unsigned len = be16(input + pos + 2);
        REQUIRE(len >= 2 && pos + 2 + len <= stop);
        pos += 4;
        size_t end = pos + len - 2;
        if (marker == 0xc4) {
            while (pos < end) {
                REQUIRE(end - pos >= 17);
                unsigned index = input[pos++];
                REQUIRE(index <= 1 && !(tables & (1u << index)));
                tables |= 1u << index;
                struct codebook *c = &dc[index];
                unsigned code = 0, total = 0;
                for (unsigned i = 1; i <= 16; i++) {
                    c->first[i] = code;
                    c->count[i] = input[pos++];
                    c->offset[i] = total;
                    total += c->count[i];
                    code += c->count[i];
                    REQUIRE(code < (1u << i));
                    code <<= 1;
                }
                REQUIRE(total && total <= 15 && end - pos >= total);
                for (unsigned i = 0; i < total; i++) {
                    c->values[i] = input[pos++];
                    REQUIRE(c->values[i] <= 14);
                }
            }
        } else if (marker == 0xc3) {
            const uint8_t components[] = {2, 1, 17, 0, 2, 17, 0};
            REQUIRE(len == 14 && !sof && input[pos] == 14);
            REQUIRE(be16(input + pos + 1) == height && be16(input + pos + 3) * 2 == width);
            REQUIRE(!memcmp(input + pos + 5, components, sizeof(components)));
            sof = 1;
        } else if (marker == 0xda) {
            const uint8_t selectors[] = {2, 1, 0, 2, 16, 1, 0, 0};
            REQUIRE(len == 10 && !memcmp(input + pos, selectors, sizeof(selectors)));
            scan = 1;
            pos = end;
            break;
        } else return __LINE__;
        pos = end;
    }
    REQUIRE(tables == 3 && sof && scan);
    int above[2] = {8192,8192};
    for (unsigned row = 0; row < height; row++) {
        int previous[2] = {above[0], above[1]};
        uint32_t packed = 0;
        unsigned used = 0, output = 0;
        uint16_t pixels[MAX_WIDTH];
        uint8_t bytes[MAX_WIDTH * 14 / 8];
        for (unsigned x = 0; x < width; x++) {
            unsigned c = x & 1;
            int length = category(&dc[c]);
            REQUIRE(length >= 0);
            int diff = bits((unsigned)length);
            REQUIRE(diff >= 0);
            if (length && diff < (1 << (length - 1))) diff -= (1 << length) - 1;
            int sample = previous[c] + diff;
            REQUIRE(sample >= 0 && sample < (1 << 14));
            previous[c] = sample;
            if (x < 2) above[c] = sample;
            if (preview) {
                pixels[x] = sample;
                continue;
            }
            packed = (packed << 14) | (unsigned)sample;
            used += 14;
            if (used >= 16) {
                used -= 16;
                bytes[output++] = packed >> used;
                bytes[output++] = packed >> (used + 8);
            }
        }
        if (preview) {
            REQUIRE(fwrite(pixels, sizeof(*pixels), width, stdout) == width);
            continue;
        }
        REQUIRE(!used && fwrite(bytes, 1, output, stdout) == output);
    }
    REQUIRE(pos == stop && !fflush(stdout));
    return 0;
}

int main(int argc, char **argv)
{
    /* Native uint16 samples for the local GUI only. */
    int preview = argc == 4 && !strcmp(argv[3], "--unpacked");
    if (argc != 3 && !preview) return 2;
    unsigned width = strtoul(argv[1], NULL, 10), height = strtoul(argv[2], NULL, 10);
    if (!((width == 2232 && (height == 1261 || height == 936)) || (width == 1920 && height == 1080) ||
          (width == 1280 && height == 720))) return 2;
    int rc = decode(width, height, preview);
    if (rc) fprintf(stderr, "invalid Canon SOF3 frame at check %d\n", rc);
    return rc ? 1 : 0;
}
