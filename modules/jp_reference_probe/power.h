/* JPW core 0 power IDs from 1AC12B0 after FE9794EA. */
static unsigned power_ids[]={0x121,0x105,0x44,2,0x83,0x89,0x86,0x135};
static void power0(int acquire)
{
    void (*post)(unsigned*)=(void*)(acquire?0xfe2f599f:0xfe2f5a21);
    post(power_ids);
}
