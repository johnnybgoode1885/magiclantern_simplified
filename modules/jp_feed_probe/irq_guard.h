/* Marius must be idle. Omar acquires 0/1 together, then 2 for RAW. */
static int jpeg_irq_state(unsigned cores)
{
    for (unsigned i=0; i<3; ++i) {
        unsigned handler = i<cores ? 0x1c34561 + 8*i : 0;
        if (READ(0x20420 + 128*i) || ram(0x1aca274 + 128*i) != handler)
            return 0;
    }
    return 1;
}
