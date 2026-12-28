/* Disable the separate AF readout. Check the stock values before editing the copy. */
enum
{
    NEVER = 0x3fffff
};
static int afset(uint32_t *l, unsigned n, unsigned swap, unsigned make, unsigned reg, uint32_t stock,
                 uint32_t want)
{
    uint32_t *p = find(l, n, swap, reg);
    if (!p)
        return 0;
    uint32_t v = swap ? halves(*p) : *p, x = v & 0x3fffff;
    if (!make)
        return x == want;
    if (x != stock)
        return 0;
    v = reg << 22 | want;
    *p = swap ? halves(v) : v;
    return 1;
}
static int afoff(uint32_t *l, unsigned n, unsigned swap, unsigned make)
{
    if (swap)
        return afset(l, n, 1, make, 0x127, 0x115ab2, NEVER) && (afset(l, n, 1, make, 0x6c, 0, 0x080000));
    static const uint32_t r[][3] = {
        {0x53, 0x0102be, 0x0001ec}, {0x5b, 0x0b610f, NEVER},    {0x5c, 0x13e0b2, 0x0d517f},
        {0x5d, 0x0868b0, 0x3ff97d}, {0x60, 0x010154, 0x000fff}, {0xda, 0x0efa06, NEVER},
        {0xdc, NEVER, 0x086934},    {0xde, 0x0efa06, NEVER},    {0xe0, 0x0efa06, 0x086934},
        {0xfe, 0x1149da, NEVER},    {0x127, 0x115ab2, NEVER},   {0xd3, 0x000007, 0x000008},
        {0xd4, 0x004008, 0x004809}};
    if (!afset(l, n, 0, make, 0x6c, 0, 0x080000))
        return 0;
    for (unsigned i = 0; i < sizeof(r) / sizeof(r[0]); i++)
        if (!afset(l, n, 0, make, r[i][0], r[i][1], r[i][2]))
            return 0;
    return 1;
}
