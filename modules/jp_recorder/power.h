/* JPW core 0 power IDs from 1AC12B0 after FE9794EA. */
static unsigned power_ids[8];
static int power_ready(void)
{
    if (!ML5D4_CHECK(0xfe892044, 0xc1c27fb9u)) return 0;
    power_ids[0] = 0x121;
    power_ids[1] = 0x105;
    for (unsigned i = 0; i < 6; ++i)
        power_ids[i+2] = READ(0xfe892044 + i*4);
    return 1;
}
static void power0(int acquire)
{
    void (*post)(unsigned*)=(void*)(acquire?0xfe2f599f:0xfe2f5a21);
    post(power_ids);
}
