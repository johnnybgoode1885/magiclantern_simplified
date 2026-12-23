/* Canon's movie sharpening table, 5D Mark IV 1.3.3.
 *
 * Canon looks up one amount per format row, per alternate set and per
 * Picture Style sharpness 0..7, and copies it into every Live View picture
 * block it builds. Zeroing all entries gives amount 0 for any style.
 * The includer supplies rd32, rd16 and wr16 (tests use a fake memory). */

#define ROM_MARK_ADDR   0xFEB69314u /* pointer stored in ROM, equals ROM_MARK */
#define ROM_MARK        0xFEF24CDDu
#define CTRL_ADDR       0x0003864Cu /* Live View picture controller, starts with ROM_MARK */
#define CTRL_WORK_ADDR  0x00038BDCu /* controller -> work area */
#define TUNING_PTR_ADDR 0x006B531Cu /* pointer to the loaded tuning data */
#define TUNING_BASE     0x7E15C3C0u
#define TABLE_ADDR      (TUNING_BASE + 0x4700)
#define TABLE_LEN       80
#define FACTORY_FLAGS   0x7E15C3B4u /* bit 8: copy fixed defaults, skip the table */
#define LIVE_ROOTS      0x1330      /* work area -> 8 picture block pointers */
#define LIVE_BLOCKS     8

static const uint16_t stock_table[TABLE_LEN] = {
     8, 50, 70,  90, 110, 130, 150, 170,    8, 50, 70,  90, 110, 130, 150, 170,
    25, 40, 55,  70,  90, 108, 125, 140,   40, 68, 98, 120, 150, 170, 200, 220,
    10, 25, 40,  70,  90, 125, 140, 160,   20, 40, 68, 120, 150, 170, 220, 235,
    25, 40, 55,  70,  90, 108, 125, 140,   40, 68, 98, 120, 150, 170, 200, 220,
    25, 40, 55,  70,  90, 108, 125, 140,   40, 68, 98, 120, 150, 170, 200, 220,
};

enum table_state
{
    TABLE_WRONG_FIRMWARE,   /* addresses do not match: never write */
    TABLE_NOT_LOADED,       /* Canon has not set up the tuning data yet */
    TABLE_CHANGED,          /* neither stock nor all zero: never write */
    TABLE_FACTORY_MODE,     /* Canon would bypass the table: never write */
    TABLE_STOCK,
    TABLE_OFF,
};

static enum table_state table_check(void)
{
    if (rd32(ROM_MARK_ADDR) != ROM_MARK) return TABLE_WRONG_FIRMWARE;

    uint32_t ctrl = rd32(CTRL_ADDR);
    uint32_t tuning = rd32(TUNING_PTR_ADDR);
    if (!ctrl || !tuning) return TABLE_NOT_LOADED;
    if (ctrl != ROM_MARK || tuning != TUNING_BASE) return TABLE_WRONG_FIRMWARE;
    if (rd32(FACTORY_FLAGS) & 0x100) return TABLE_FACTORY_MODE;

    int stock = 0, zero = 0;
    for (int i = 0; i < TABLE_LEN; i++)
    {
        uint16_t v = rd16(TABLE_ADDR + 2 * i);
        stock += v == stock_table[i];
        zero += v == 0;
    }
    return stock == TABLE_LEN ? TABLE_STOCK
         : zero == TABLE_LEN  ? TABLE_OFF
         : TABLE_CHANGED;
}

/* Write only when the whole table is in the opposite known state. */
static enum table_state table_set(int off)
{
    enum table_state s = table_check();
    if (s == (off ? TABLE_STOCK : TABLE_OFF))
    {
        for (int i = 0; i < TABLE_LEN; i++)
            wr16(TABLE_ADDR + 2 * i, off ? 0 : stock_table[i]);
        s = table_check();
    }
    return s;
}

/* Is the running picture free of sharpening? 1 yes, 0 no, -1 unknown. */
static int live_is_off(void)
{
    uint32_t work = rd32(CTRL_WORK_ADDR);
    if (work >> 28 != 4 || work & 3) return -1;
    for (int i = 0; i < LIVE_BLOCKS; i++)
    {
        uint32_t root = rd32(work + LIVE_ROOTS + 4 * i);
        if (root >> 28 != 4 || root & 3) return -1;
        if (rd16(root + 0x49C) || rd16(root + 0x177C)) return 0;
    }
    return 1;
}
