
#include "dryos.h"
#include "edmac.h"

#ifdef CONFIG_5D4
#define NUM_EDMAC_CHANNELS 50
#define NUM_EDMAC_CONNECTIONS 134
#define NUM_EDMAC_WRITE_CHANNELS 26

/*
 * 5D4 1.3.3 ROM table FEB82484 (50 x {base, flags}); flags bit0 = write, bit1 = read
 */
static const uint32_t edmac_bases_5d4[50] =
{
    0xD0004000, 0xD0004100, 0xD0004200, 0xD0004300,
    0xD0026000, 0xD0026100, 0xD0026200, 0xD0026300, 0xD0026400, 0xD0026500, 0xD0026600,
    0xD0030000, 0xD0030100, 0xD0030200, 0xD0030300, 0xD0030400, 0xD0030500, 0xD0030600,
    0xD0058300, 0xD0058400, 0xD0058500, 0xD0058600,
    0xD0058000, 0xD0058100, 0xD0058200, 0xD0057000,
    0xD0004800, 0xD0004900, 0xD0004A00, 0xD0004B00, 0xD0004C00, 0xD0004D00,
    0xD0026B00, 0xD0026C00, 0xD0026D00,
    0xD0030800, 0xD0030900, 0xD0030A00, 0xD0030B00, 0xD0030C00, 0xD0030D00,
    0xD0058C00, 0xD0058D00,
    0xD0026800, 0xD0026900, 0xD0026A00,
    0xD0058800, 0xD0058900, 0xD0058A00, 0xD0058B00,
};
#else
#define WRITE(x) (x)
#define READ(x)  (0x80000000 | (x))

#define IS_USED(ch) ((ch) < NUM_EDMAC_CHANNELS && edmac_chanlist[ch] != 0xFFFFFFFF)
#define IS_WRITE(ch) (((ch) & 8) == 0)
#define IS_READ(ch)  (((ch) & 8) != 0)

/* channel usage for 5D3 */
/* from LockEngineResources:
 * write_edmac_resources:
 *   0, 1, 2, 3, 4, 5, 6, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x20, 0x21
 * read_edmac_resources:
 *   8, 9, 0xA, 0xB, 0xC, 0xD, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x28, 0x29, 0x2A, 0x2B
 */
static uint32_t edmac_chanlist[] = 
{
    WRITE(0),  WRITE(1),  WRITE(2),   WRITE(3),   WRITE(4),   WRITE(5),   WRITE(6),   0xFFFFFFFF,
    READ(0),   READ(1),   READ(2),    READ(3),    READ(4),    READ(5),    0xFFFFFFFF, 0xFFFFFFFF,
    WRITE(7),  WRITE(8),  WRITE(9),   WRITE(10),  WRITE(11),  WRITE(12),  WRITE(13),  0xFFFFFFFF,
    READ(6),   READ(7),   READ(8),    READ(9),    READ(10),   READ(11),   0xFFFFFFFF, 0xFFFFFFFF,
    WRITE(14), WRITE(15), 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF,
    READ(12),  READ(13),  READ(14),   READ(15),   0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF,
};

#ifdef CONFIG_DIGIC_V
#define NUM_EDMAC_CHANNELS 48
#else
#define NUM_EDMAC_CHANNELS 32
#endif

/* not sure */
/* guess: from 0xC0F05020 to 0xC0F05200 we have read connections */
#define NUM_EDMAC_CONNECTIONS 120

// Old devs thought these arrays held channel IDs, I'm not convinced.
// They claim this came from LockEngineResources.  That takes a struct,
// which doesn't directly contain any channels.  It does contain pResources.
// If you walk the resource blocks, you can find IDs much higher than
// max EDMAC channels ("Channel < EDMAC_NUM").
//
// So, I guess either:
// - these are not channels (I think maybe device IDs / "Connections")
// - these are channels but not all channels are EDMAC channels, and res locks can contain those too
// - some chance these are PwrMng IDs, if those are different from device IDs
//   - unlikely, given "ELD_PWRMNG_MODULE_MAX_NUM" compares against 14b
/* http://www.magiclantern.fm/forum/index.php?topic=6740 */
static uint32_t write_edmacs[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x20, 0x21};
static uint32_t read_edmacs[]  = {0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x28, 0x29, 0x2A, 0x2B};
#endif

// Returns the channel's index within its direction, or -1 if unused.
uint32_t edmac_channel_to_index(uint32_t channel)
{
#ifdef CONFIG_5D4
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    return channel < NUM_EDMAC_WRITE_CHANNELS ? channel : channel - NUM_EDMAC_WRITE_CHANNELS;
#else
    if (!IS_USED(channel))
    {
        return -1;
    }
    
    uint32_t direction = edmac_get_dir(channel);
    
    switch (direction)
    {
        case EDMAC_DIR_READ:
        {
            for (int i = 0; i < COUNT(read_edmacs); i++)
                if (read_edmacs[i] == channel)
                    return i;
            break;
        }
        case EDMAC_DIR_WRITE:
        {
            for (int i = 0; i < COUNT(write_edmacs); i++)
                if (write_edmacs[i] == channel)
                    return i;
        }
    }
    
    return -1;
#endif
}

uint32_t edmac_index_to_channel(uint32_t index, uint32_t direction)
{
#ifdef CONFIG_5D4
    if (direction == EDMAC_DIR_WRITE && index < NUM_EDMAC_WRITE_CHANNELS)
    {
        return index;
    }

    if (direction == EDMAC_DIR_READ && index < NUM_EDMAC_CHANNELS - NUM_EDMAC_WRITE_CHANNELS)
    {
        return index + NUM_EDMAC_WRITE_CHANNELS;
    }

    return -1;
#else
    if (index >= COUNT(read_edmacs))
    {
        return -1;
    }
    
    switch (direction)
    {
        case EDMAC_DIR_READ:
            return read_edmacs[index];
            
        case EDMAC_DIR_WRITE:
            return write_edmacs[index];
    }
    
    return -1;
#endif
}

uint32_t edmac_get_dir(uint32_t channel)
{
#ifdef CONFIG_5D4
    if (channel < NUM_EDMAC_WRITE_CHANNELS)
    {
        return EDMAC_DIR_WRITE;
    }

    if (channel < NUM_EDMAC_CHANNELS)
    {
        return EDMAC_DIR_READ;
    }
#else
    if (!IS_USED(channel))
    {
        return EDMAC_DIR_UNUSED;
    }
    
    if (IS_WRITE(channel))
    {
        return EDMAC_DIR_WRITE;
    }
    
    if (IS_READ(channel))
    {
        return EDMAC_DIR_READ;
    }
    
#endif
    return EDMAC_DIR_UNUSED;
}

uint32_t edmac_get_base(uint32_t channel)
{
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

#ifdef CONFIG_5D4
    return edmac_bases_5d4[channel];
#else
    uint32_t bases[] = { 0xC0F04000, 0xC0F26000, 0xC0F30000 };
    uint32_t edmac_block = channel >> 4;
    uint32_t edmac_num = channel & 0x0F;
    
    return bases[edmac_block] + (edmac_num << 8);
#endif
}

#ifndef CONFIG_5D4
static uint32_t edmac_get_block(uint32_t mmio_addr)
{
    switch (mmio_addr & 0xFFFFF000)
    {
        case 0xC0F04000: return 0;
        case 0xC0F26000: return 1;
        case 0xC0F30000: return 2;
        default: return 0xFFFFFFFF;
    }
}
#endif

uint32_t edmac_get_channel(uint32_t mmio_addr)
{
#ifdef CONFIG_5D4
    uint32_t base = mmio_addr & 0xFFFFFF00;
    for (uint32_t channel = 0; channel < NUM_EDMAC_CHANNELS; channel++)
    {
        if (edmac_bases_5d4[channel] == base)
        {
            return channel;
        }
    }

    return 0xFFFFFFFF;
#else
    uint32_t block = edmac_get_block(mmio_addr);
    if (block == 0xFFFFFFFF)
    {
        return 0xFFFFFFFF;
    }

    uint32_t ch = ((mmio_addr >> 8) & 0xF) + block * 16;
    //ASSERT(edmac_get_dir(ch) != EDMAC_DIR_UNUSED);
    //ASSERT(edmac_get_base(ch) == reg);
    return ch;
#endif
}

uint32_t edmac_get_state(uint32_t channel)
{
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }
    
    /* this one is retrieved by EngDrvIn (reading directly from the register, not the cached value) */
    volatile uint32_t *reg = mem_aligned_word(edmac_get_base(channel));
    return reg ? *reg : UINT32_MAX;
}

uint32_t edmac_get_flags(uint32_t channel)
{
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    return shamem_read(edmac_get_base(channel) + 0x04);
}

uint32_t edmac_get_address(uint32_t channel)
{
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    return shamem_read(edmac_get_base(channel) + 0x08);
}

uint32_t edmac_get_pointer(uint32_t channel)
{
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    volatile uint32_t *reg = mem_aligned_word(edmac_get_base(channel) + 0x08);
    return reg ? *reg : UINT32_MAX;
}

uint32_t edmac_get_length(uint32_t channel)
{
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    return shamem_read(edmac_get_base(channel) + 0x10);
}

uint32_t edmac_get_connection(uint32_t channel, uint32_t direction)
{
#ifdef CONFIG_5D4
#ifdef EDMAC_CONN_TABLE_ADDR
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    if (direction != edmac_get_dir(channel))
    {
        return 0xFF;
    }

    uint32_t entry = MEM(EDMAC_CONN_TABLE_ADDR + channel * sizeof(uint32_t));
    if (direction == EDMAC_DIR_WRITE && entry == 0)
    {
        return 0xFF;
    }

    if (direction == EDMAC_DIR_WRITE)
    {
        /* The shadow indexes only the low 20 bits. */
        if (entry < 0xD0000000 || entry > 0xD00FFFFC || (entry & 3))
        {
            return 0xFF;
        }

        return shamem_read(entry);
    }

    /* Read code zero is valid for channel 26. Unused selectors may
     * also contain zero, so do not choose between duplicate matches.
     * This reports a selector match only, not an active transfer. */
    uint32_t match = 0xFF;
    for (uint32_t conn = 0; conn < NUM_EDMAC_CONNECTIONS; conn++)
    {
        uint32_t offset = MEM(EDMAC_READ_ROUTES + 12 * conn);
        /* Read routes must remain in the selector register page. */
        if ((offset & 3) || offset >= 0x1000) return 0xFF;
        if (shamem_read(EDMAC_SELECTOR_BASE + offset) == entry)
        {
            if (match != 0xFF) return 0xFF;
            match = conn;
        }
    }
    return match;
#else
    (void)channel;
    (void)direction;
#endif
    return 0xFF;
#else
    if (channel >= NUM_EDMAC_CHANNELS)
    {
        return -1;
    }

    uint32_t addr = 0;
    
    if(direction == EDMAC_DIR_READ)
    { 
        uint32_t dest_chan = 0;
        uint32_t edmac_num = channel & 0x0F;
        
        if ( channel >= 24 )
        {
            if ( channel < 40 )
            {
                dest_chan = edmac_num - 2;
            }
            else
            {
                dest_chan = edmac_num + 4;
            }
        }
        else
        {
            dest_chan = channel - 8;
        }
        
        for(uint32_t pos = 0; pos < NUM_EDMAC_CONNECTIONS; pos++)
        {
            addr = 0xC0F05020 + (4 * pos);
            uint32_t dst = shamem_read(addr);
            
            if(dst == dest_chan)
            {
                return pos;
            }
        }
        
        return 0xFF;        
    }
    else
    {
        if (channel == 16)
        {
            addr = 0xC0F0501C;
        }
        else if (channel < 16)
        {
            addr = 0xC0F05000 + (4 * channel);
        }
        else /* channel > 16 */
        {
            uint32_t pos = 0;
            
            if ( channel < 32 )
            {
                pos = channel - 1;
            }
            else
            {
                pos = channel + 6;
            }
            addr = 0xC0F05200 + (4 * (pos & 0x0F));
        }
    }
    return shamem_read(addr);
#endif
}

int edmac_fix_off1(int32_t off)
{
    /* FE14736C uses a 19-bit off1 mask and a full word for off2. */
#if defined(CONFIG_DIGIC_V) || defined(CONFIG_5D4)
    const int off1_bits = 19;
#else
    const int off1_bits = 17; /* checked on DIGIC 3 and 4 */
#endif

    return (int32_t)((uint32_t)off << (32-off1_bits)) >> (32-off1_bits);
}

int edmac_fix_off2(int32_t off)
{
    /* FE14736C uses a 19-bit off1 mask and a full word for off2. */
#if defined(CONFIG_DIGIC_V) || defined(CONFIG_5D4)
    const int off2_bits = 32;
#else
    const int off2_bits = 28; /* checked on DIGIC 3 and 4 */
#endif

    return (int32_t)((uint32_t)off << (32-off2_bits)) >> (32-off2_bits);
}

struct edmac_info edmac_get_info(uint32_t channel)
{
    uint32_t base = edmac_get_base(channel);
    if (base == (uint32_t)-1) return (struct edmac_info){0};
    struct edmac_info info = {
        .xa    = shamem_read(base + 0x14) & 0xFFFF,
        .xb    = shamem_read(base + 0x10) & 0xFFFF,
        .xn    = shamem_read(base + 0x0C) & 0xFFFF,
        .ya    = shamem_read(base + 0x14) >> 16,
        .yb    = shamem_read(base + 0x10) >> 16,
        .yn    = shamem_read(base + 0x0C) >> 16,
        .off1a = edmac_fix_off1(shamem_read(base + 0x20)),
        .off1b = edmac_fix_off1(shamem_read(base + 0x18)),
        .off2a = edmac_fix_off2(shamem_read(base + 0x24)),
        .off2b = edmac_fix_off2(shamem_read(base + 0x1C)),
        .off3  = edmac_fix_off2(shamem_read(base + 0x28)),
    };
    return info;
}

// Great, a "total size" function that can return two different sizes.
// FIXME: split this into two different top-level functions.
uint32_t edmac_get_total_size(struct edmac_info *info, int include_offsets)
{
    /* Compute modulo 2^32 even for large tiles and negative skips. */
    uint32_t xa = info->xa; uint32_t xb = info->xb; uint32_t xn = info->xn;
    uint32_t ya = info->ya; uint32_t yb = info->yb; uint32_t yn = info->yn;
    uint32_t off1a = info->off1a; uint32_t off1b = info->off1b;
    uint32_t off2a = info->off2a; uint32_t off2b = info->off2b;
    uint32_t off3  = info->off3;
    
    /* actual amount of data transferred */
    uint32_t transfer_data_size =
        (xa * (ya+1) * xn + xb * (ya+1)) * yn +
        (xa * (yb+1) * xn + xb * (yb+1));
    
    /* total size covered, including offsets */
    uint32_t transfer_data_skip_size =
        (((xa + off1a) * ya + xa + off2a) * xn +
         ((xb + off1b) * ya + xb + off3)) * yn +
        (((xa + off1a) * yb + xa + off2b) * xn +
          (xb + off1b) * yb + xb + off3);
    
    return (include_offsets)
        ? transfer_data_skip_size
        : transfer_data_size;
}

#ifdef CONFIG_5D4
/* FE1478F2 preserves all other mode bits. */
#define EDMAC_BYTES_PER_TRANSFER_MASK 0x40001000u
#elif defined(CONFIG_DIGIC_V)
#define EDMAC_BYTES_PER_TRANSFER_MASK EDMAC_BYTES_PER_TRANSFER_MASK_D5
#else
#define EDMAC_BYTES_PER_TRANSFER_MASK EDMAC_BYTES_PER_TRANSFER_MASK_D4
#endif

uint32_t edmac_bytes_per_transfer(uint32_t flags)
{
    switch (flags & EDMAC_BYTES_PER_TRANSFER_MASK)
    {
        case EDMAC_16_BYTES_PER_TRANSFER:
        case EDMAC_16_BYTES_PER_TRANSFER | EDMAC_8_BYTES_PER_TRANSFER:
            return 16;
        case EDMAC_8_BYTES_PER_TRANSFER:
        case EDMAC_8_BYTES_PER_TRANSFER & EDMAC_16_BYTES_PER_TRANSFER:
            return 8;
        case EDMAC_4_BYTES_PER_TRANSFER:
        case EDMAC_4_BYTES_PER_TRANSFER | EDMAC_2_BYTES_PER_TRANSFER:
            return 4;
        case EDMAC_2_BYTES_PER_TRANSFER:
        case EDMAC_2_BYTES_PER_TRANSFER & EDMAC_4_BYTES_PER_TRANSFER:
            return 2;
    }
    return 0;
}
