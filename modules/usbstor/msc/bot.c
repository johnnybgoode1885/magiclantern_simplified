/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "bot.h"

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t be32(const uint8_t *p)
{
    return p[3] | (p[2] << 8) | (p[1] << 16) | ((uint32_t)p[0] << 24);
}
static uint32_t be16(const uint8_t *p) { return (p[0] << 8) | p[1]; }
static void putle(uint8_t *p, uint32_t x)
{
    for (int i = 0; i < 4; i++) p[i] = x >> (8 * i);
}
static void putbe(uint8_t *p, uint32_t x)
{
    for (int i = 0; i < 4; i++) p[3-i] = x >> (8 * i);
}

int bot_init(struct bot *b, const struct bot_medium *media)
{
    if (!b || !media || !media->sectors || !media->read || (media->write && !media->flush))
        return 0;
    *b = (struct bot){.media = *media};
    return 1;
}

void bot_reset(struct bot *b)
{
    b->phase = BOT_CBW;
    b->recovery = 0;
    b->left = 0;
}

int bot_class(struct bot *b, const uint8_t setup[8], uint8_t *reply)
{
    if (setup[2] || setup[3] || setup[4] || setup[5] || setup[7]) return -1;
    if (setup[0] == 0xa1 && setup[1] == 0xfe && setup[6] == 1)
    {
        reply[0] = 0;
        return 1;
    }
    if (setup[0] == 0x21 && setup[1] == 0xff && !setup[6])
    {
        bot_reset(b);
        return 0;
    }
    return -1;
}

static int stall(struct bot *b)
{
    b->phase = BOT_RESET;
    return -1;
}

static void fail(struct bot *b, unsigned key, unsigned asc, unsigned ascq)
{
    b->status = 1;
    b->key = key;
    b->asc = asc;
    b->ascq = ascq;
    b->left = 0;
    b->write = 0;
}

static int flush(struct bot *b)
{
    if (!b->media.flush || b->media.flush(b->media.opaque)) return 1;
    fail(b, 3, 0x0c, 2);
    return 0;
}

static unsigned minimum(unsigned x, unsigned y) { return x < y ? x : y; }

static void command(struct bot *b, const uint8_t *c, unsigned n, int host_in)
{
    uint8_t *r = b->small;
    unsigned wanted = 0;
    int data_out = 0;
    unsigned required = c[0] < 0x20 ? 6 : c[0] < 0x60 ? 10 : 16;
    b->status = b->write = b->size = 0;
    b->left = 0;
    for (unsigned i = 0; i < sizeof(b->small); i++) r[i] = 0;
    if (n < required)
        fail(b, 5, 0x24, 0);
    else if (b->removed && c[0] != 0x12 && c[0] != 0x03 && c[0] != 0x1b)
        fail(b, 2, 0x3a, 0);
    else switch (c[0])
    {
        case 0x00: /* TEST UNIT READY */
            break;
        case 0x03: /* REQUEST SENSE */
            r[0] = 0x70; r[2] = b->key; r[7] = 10;
            r[12] = b->asc; r[13] = b->ascq;
            b->key = b->asc = b->ascq = 0;
            wanted = minimum(c[4], 18);
            break;
        case 0x12: /* INQUIRY */
            if ((c[1] & 3) || c[2])
            {
                fail(b, 5, 0x24, 0);
                break;
            }
            r[1] = 0x80; r[2] = 4; r[3] = 2; r[4] = 31;
            for (int i = 0; i < 28; i++) r[i+8] = "ML      5D4 Virtual Disk0001"[i];
            wanted = minimum(be16(c+3), 36);
            break;
        case 0x1a: /* MODE SENSE(6) */
        case 0x5a: /* MODE SENSE(10) */
        {
            unsigned ten = c[0] == 0x5a;
            unsigned len = ten ? 8 : 4;
            unsigned page = c[2] & 0x3f;
            if (page != 0 && page != 8 && page != 0x3f)
            {
                fail(b, 5, 0x24, 0);
                break;
            }
            if (!b->media.write) r[ten ? 3 : 2] = 0x80;
            if (page)
            {
                r[len] = 8;
                r[len+1] = 18;
                len += 20; /* write cache disabled */
            }
            r[ten] = len - (ten ? 2 : 1);
            wanted = minimum(ten ? be16(c+7) : c[4], len);
            break;
        }
        case 0x1b: /* START STOP UNIT */
            if (b->residue) { fail(b, 5, 0x24, 0); break; }
            if ((c[4] & 3) == 2)
            {
                if (b->prevent) fail(b, 5, 0x53, 2);
                else if (flush(b)) b->removed = 1;
            }
            if ((c[4] & 3) == 3) b->removed = 0;
            break;
        case 0x1e: /* PREVENT ALLOW MEDIUM REMOVAL */
            if (b->residue) fail(b, 5, 0x24, 0);
            else b->prevent = c[4] & 1;
            break;
        case 0x23: /* READ FORMAT CAPACITIES */
            r[3] = 8; putbe(r+4, b->media.sectors); r[8] = 2; r[10] = 2;
            wanted = minimum(be16(c+7), 12);
            break;
        case 0x25: /* READ CAPACITY(10) */
            putbe(r, b->media.sectors - 1);
            putbe(r+4, BOT_SECTOR);
            wanted = 8;
            break;
        case 0x28: /* READ(10) */
        case 0x2a: /* WRITE(10) */
        {
            unsigned count = be16(c+7);
            if (!count) break;
            b->lba = be32(c+2);
            data_out = c[0] == 0x2a;
            if (b->lba >= b->media.sectors || count > b->media.sectors - b->lba)
                fail(b, 5, 0x21, 0);
            else if (data_out && !b->media.write)
                fail(b, 7, 0x27, 0);
            else
            {
                wanted = count * BOT_SECTOR;
                b->write = data_out;
            }
            break;
        }
        case 0x35: /* SYNCHRONIZE CACHE(10) */
            flush(b);
            break;
        default:
            fail(b, 5, 0x20, 0);
            break;
    }
    if (wanted && (host_in == data_out || b->residue < wanted ||
                   (data_out && b->residue != wanted)))
    {
        /* Reject malformed writes before touching a sector. */
        b->status = 2;
        b->recovery = 1;
        b->write = 0;
        wanted = 0;
    }
    b->left = wanted;
    if (wanted <= sizeof(b->small)) b->size = wanted;
    b->phase = !b->residue ? BOT_CSW : host_in ? BOT_IN : BOT_OUT;
}

int bot_out(struct bot *b, const uint8_t *data, uint32_t length)
{
    if (b->phase == BOT_CBW)
    {
        if (length != 31 || le32(data) != 0x43425355 || data[13] ||
            (data[12] & 0x7f) || !data[14] || data[14] > 16)
            return stall(b);
        b->tag = le32(data+4);
        b->residue = le32(data+8);
        command(b, data+15, data[14], !!data[12]);
        return 31;
    }
    if (b->phase != BOT_OUT || !length || length > b->residue)
        return stall(b);
    if (!b->write)
    {
        /* Accept and discard a rejected OUT data stage. Preserve CSW residue. */
        if (length > b->residue - b->left) return stall(b);
        b->left += length;
        if (b->left == b->residue) b->phase = BOT_CSW;
        return (int)length;
    }
    if (length > b->left || length % BOT_SECTOR) return stall(b);
    if (!b->media.write(b->media.opaque, b->lba, data, length / BOT_SECTOR))
    {
        fail(b, 3, 0x0c, 2);
        b->left = length;
        if (b->left == b->residue) b->phase = BOT_CSW;
        return (int)length;
    }
    b->lba += length / BOT_SECTOR;
    b->residue -= length;
    b->left -= length;
    if (!b->left)
    {
        /* Windows and Linux may skip SYNCHRONIZE CACHE when caching is off. */
        flush(b);
        b->phase = BOT_CSW;
    }
    return (int)length;
}

int bot_in(struct bot *b, uint8_t *data, uint32_t length)
{
    if (b->phase == BOT_CSW)
    {
        if (length < 13) return stall(b);
        putle(data, 0x53425355);
        putle(data+4, b->tag);
        putle(data+8, b->residue);
        data[12] = b->status;
        b->phase = b->recovery ? BOT_RESET : BOT_CBW;
        return 13;
    }
    if (b->phase != BOT_IN || !length) return stall(b);
    unsigned n = minimum(length, b->left);
    if (b->size)
    {
        for (unsigned i = 0; i < n; i++)
            data[i] = b->small[b->size - b->left + i];
    }
    else if (n)
    {
        if (n % BOT_SECTOR) return stall(b);
        if (!b->media.read(b->media.opaque, b->lba, data, n / BOT_SECTOR))
        {
            fail(b, 3, 0x11, 0);
            n = 0;
        }
        b->lba += n / BOT_SECTOR;
    }
    b->left -= n;
    b->residue -= n;
    if (!b->left && (!b->residue || n < length || n % BOT_SECTOR)) b->phase = BOT_CSW;
    return (int)n;
}
