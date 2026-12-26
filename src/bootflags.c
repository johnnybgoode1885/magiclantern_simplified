/** \file
 * Autoboot flag control
 */
#include "dryos.h"
#include "bmp.h"

#ifdef CONFIG_5D4
/* RAM4[0x9448] is FE3E0315 (code), not a second device.
 * Do not issue sector writes through the generic dual-slot layout. */
int bootflag_write_bootblock(void)
{
    return 0;
}
#else
/* CF/SD device structure. we have two types which have different parameter order and little differences in behavior */
#if !defined(CONFIG_500D) && !defined(CONFIG_50D) && !defined(CONFIG_5D2) && !defined(CONFIG_40D)
struct cf_device
{
    /* type b always reads from raw sectors */
    int (*read_block)(
        struct cf_device * dev,
        void * buf,
        uintptr_t block,
        size_t num_blocks
    );

    int (*write_block)(
        struct cf_device * dev,
        const void * buf,
        uintptr_t block,
        size_t num_blocks
    );
    
    /* is 7D the only one with two null pointers between? */
#if defined(CONFIG_7D)
    void *null_1;
    void *null_2;
#endif

    void * io_control;
    void * soft_reset;
};
#else
struct cf_device
{
    /* If block has the top bit set the physical blocks will be read instead of from the first partition.  Cool. */
    int (*read_block)(
        struct cf_device * dev,
        uintptr_t block,
        size_t num_blocks,
        void * buf
    );

    int (*write_block)(
        struct cf_device * dev,
        uintptr_t block,
        size_t num_blocks,
        const void * buf
    );
    
    void * io_control;
    void * soft_reset;
};

#endif

extern struct cf_device * const cf_device[];
extern struct cf_device * const sd_device[];

struct partition_table 
{
    uint8_t state; // 0x80 = bootable
    uint8_t start_head;
    uint16_t start_cylinder_sector;
    uint8_t type;
    uint8_t end_head;
    uint16_t end_cylinder_sector;
    uint32_t sectors_before_partition;
    uint32_t sectors_in_partition;
}__attribute__((aligned,packed));


/*
 * recompute a exFAT VBR checksum in sector 12
 */

static uint32_t VBRChecksum( unsigned char octets[], int NumberOfBytes) {
   uint32_t Checksum = 0;
   int Index;
   for (Index = 0; Index < NumberOfBytes; Index++) {
     if (Index != 106 && Index != 107 && Index != 112)  // skip 'volume flags' and 'percent in use'
	 Checksum = ((Checksum <<31) | (Checksum>> 1)) + (uint32_t) octets[Index];
   }
   return Checksum;
}

static void exfat_sum(uint32_t* buffer) // size: 12 sectors (0-11)
{
    int i=0;
    uint32_t sum;

    sum = VBRChecksum((unsigned char*)buffer, (512*11));

    //~ NotifyBox(2000, "before: %x %x\nafter: %x ", buffer[(512*11)/4], buffer[(512*11)/4 + 1], sum); msleep(2000);
    
    // fill sector 11 with the checksum, repeated
    for(i=0; i<512; i+=4)
        buffer[(512*11+i)/4] = sum;
}


/* The two device structures only differ in the order of the arguments. */
#if !defined(CONFIG_500D) && !defined(CONFIG_50D) && !defined(CONFIG_5D2) && !defined(CONFIG_40D)
#define READ_BLOCKS(dev, buf, block, n)  (dev)->read_block((dev), (buf), (block), (n))
#define WRITE_BLOCKS(dev, buf, block, n) (dev)->write_block((dev), (buf), (block), (n))
#else
#define READ_BLOCKS(dev, buf, block, n)  (dev)->read_block((dev), (block), (n), (buf))
#define WRITE_BLOCKS(dev, buf, block, n) (dev)->write_block((dev), (block), (n), (buf))
#endif

/* Read sectors. A failed read leaves the 0xAA pattern in the buffer, so the
 * boot signature is missing. This does not depend on what the driver returns. */
static int read_boot_sectors(struct cf_device *dev, uint8_t *buf, uint32_t block, int n)
{
    memset(buf, 0xAA, 512 * n);
    READ_BLOCKS(dev, buf, block, n);
    return buf[510] == 0x55 && buf[511] == 0xAA;
}

/* Write sectors and compare them with what is on the card. */
static int write_boot_sectors(struct cf_device *dev, const uint8_t *buf, uint32_t block, int n)
{
    uint8_t *check = fio_malloc(512 * n);
    if (!check)
        return 0;

    WRITE_BLOCKS(dev, buf, block, n);
    int ok = read_boot_sectors(dev, check, block, n) && memcmp(check, buf, 512 * n) == 0;
    fio_free(check);
    return ok;
}

/* FAT16: is_fat16 = 1; FAT32: is_fat16 = 0 */
static int write_fat_bootflags(struct cf_device *dev, uint8_t *block, uint32_t sector, int is_fat16)
{
    if (!read_boot_sectors(dev, block, sector, 1))
        return 0;

    memcpy(block + (is_fat16 ? 0x2b : 0x47), "EOS_DEVELOP", 0xB);
    memcpy(block + (is_fat16 ? 0x40 : 0x5c), "BOOTDISK", 0x8);
    return write_boot_sectors(dev, block, sector, 1);
}

static int write_exfat_bootflags(struct cf_device *dev, uint32_t sector)
{
    /* main boot region: sectors 0-11; backup: sectors 12-23 */
    uint8_t *buffer = fio_malloc(512*24);
    if (!buffer)
        return 0;

    int ok = read_boot_sectors(dev, buffer, sector, 24)
        && memcmp(buffer + 3, "EXFAT   ", 8) == 0;

    /* sector 11 holds the checksum of the others, so it tells whether everything was read */
    if (ok)
    {
        uint32_t *sums = (uint32_t *)(buffer + 512*11);
        uint32_t sum = VBRChecksum(buffer, 512*11);
        for (int i = 0; i < 512/4; i++)
        {
            if (sums[i] != sum) ok = 0;
        }
    }

    if (ok)
    {
        memcpy(buffer + 130, "EOS_DEVELOP", 0xB);
        memcpy(buffer + 122, "BOOTDISK", 0x8);
        exfat_sum((uint32_t *) buffer);

        /* the backup region is a copy of the main one */
        memcpy(buffer + 512*12, buffer, 512*12);
        ok = write_boot_sectors(dev, buffer, sector, 24);
    }

    fio_free(buffer);
    return ok;
}

// http://www.datarescue.com/laboratory/partition.htm
// http://magiclantern.wikia.com/wiki/Bootdisk
#if !defined(CONFIG_500D) && !defined(CONFIG_50D) && !defined(CONFIG_5D2) && !defined(CONFIG_40D)
int
bootflag_write_bootblock( void )
{
    struct cf_device *dev = NULL;
#if defined(CONFIG_7D)
    dev = (struct cf_device *) cf_device[6];
#elif defined(CONFIG_5D3) || defined(CONFIG_7D2)
    // FIXME SJE the above guard can become CONFIG_DUAL_SLOT once
    // cf_device_ptr is defined for 5D4 and 5DSR
    int ml_on_cf = (get_ml_card()->drive_letter[0] == 'A');

    extern struct cf_device ** cf_device_ptr[];
    if (ml_on_cf)
    {
        dev = cf_device_ptr[0][4];
    }
    else
    {
        #if defined(CONFIG_5D3)
        dev = sd_device[1];
        #elif defined(CONFIG_7D2)
        dev = sd_device[0];
        #else
        // FIXME SJE check behaviour of 5DSR and 5D4, which will fail into this case
        dev = NULL;
        #endif
    }

#elif defined(CONFIG_R) || defined(CONFIG_200D) || defined(CONFIG_6D2) || defined(CONFIG_750D)
    // These only have one device struct.  Struct is 4 u32s,
    // first two are function pointers.  Check the "second" device
    // doesn't use the first two fields as function pointers.
    //
    // The func using "pStgDev = NULL" is a good place to find the base pointer,
    // and check if the code refs base[0] or base[1].
    dev = (struct cf_device *) sd_device[0];
#else
    dev = (struct cf_device *) sd_device[1];
#endif

    if (!dev)
    {
        return 0;
    }

    uint8_t *block = fio_malloc( 512 );
    if (!block)
    {
        return 0;
    }

    if (!read_boot_sectors(dev, block, 0, 1))
    {
        fio_free( block );
        NotifyBox(2000, "Could not read the partition table"); msleep(2000);
        return 0;
    }

    struct partition_table p;
    extern void fsuDecodePartitionTable(void* partition_address_on_card, struct partition_table * ptable);
    fsuDecodePartitionTable(block + 446, &p);

    //~ NotifyBox(1000, "decoded => %x,%x,%x", p.type, p.sectors_before_partition, p.sectors_in_partition);

    if (p.type == 6 || p.type == 0xb || p.type == 0xc) // FAT16 or FAT32
    {
        if (!write_fat_bootflags(dev, block, p.sectors_before_partition, p.type == 6))
        {
            fio_free( block );
            NotifyBox(2000, "Bootflag write failed\np.type=%d, p.sec = %d", p.type, p.sectors_before_partition); 
            msleep(2000);
            return 0;
        }
    }
    else if (p.type == 7) // ExFAT
    {
        if (!write_exfat_bootflags(dev, p.sectors_before_partition))
        {
            fio_free( block );
            NotifyBox(2000, "Bootflag write failed\np.type=%d, p.sec = %d", p.type, p.sectors_before_partition); 
            msleep(2000);
            return 0;
        }
    }
    else
    {
        fio_free( block );
        NotifyBox(2000, "Unknown partition: %d", p.type); msleep(2000);
        return 0;
    }
    fio_free( block );
    return 1; // success!
}

#else
// 500D doesn't use partition table like the 550d and other cameras.
// This method is a mix of Trammell's old code and a lot of testing / verifying by me.
// -Coutts
int
bootflag_write_bootblock( void )
{
#ifdef CONFIG_500D
    struct cf_device * const dev = sd_device[1];
#elif defined(CONFIG_50D) || defined(CONFIG_5D2) || defined(CONFIG_40D) // not good for 40D, need checking
    struct cf_device * const dev = cf_device[5];
#endif
    
    uint8_t *block = fio_malloc( 512 );
    if (!block)
        return 0;

    if (!read_boot_sectors(dev, block, 0, 1))
    {
        fio_free( block );
        NotifyBox(2000, "Could not read the boot sector"); msleep(2000);
        return 0;
    }

    int ok = 0;
    
    if( strncmp((const char*) block + 0x52, "FAT32", 5) == 0 ) //check if this card is FAT32
    {
        ok = write_fat_bootflags(dev, block, 0, 0);
    }
    else if( strncmp((const char*) block + 0x36, "FAT16", 5) == 0 ) //check if this card is FAT16
    {
        ok = write_fat_bootflags(dev, block, 0, 1);
    }
    else if( strncmp((const char*) block + 0x3, "EXFAT", 5) == 0 ) //check if this card is EXFAT
    {
        ok = write_exfat_bootflags(dev, 0);
    }
    else // if it's not FAT16 neither FAT32, don't do anything.
    {
        fio_free( block );
        NotifyBox(2000, "Unknown partition :("); msleep(2000);
        return 0;
    }
    
    fio_free( block );
    if (!ok)
    {
        NotifyBox(2000, "Bootflag write failed"); msleep(2000);
    }
    return ok;
}
#endif
#endif /* !CONFIG_5D4 */
