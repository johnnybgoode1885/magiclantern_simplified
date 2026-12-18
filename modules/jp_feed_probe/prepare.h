/* Call only when the JPEG resources are reserved and their DMA is idle. */
static unsigned set_raw0(void)
{
    unsigned (*setup)(unsigned,unsigned,unsigned,const void*,unsigned)=(void*)0xfe158263;
    return setup(0,4096,1088,(const void*)0xfeb53fc0,14);
}
