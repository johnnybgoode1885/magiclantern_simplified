/* Stop may return before the routing shadow is fully cleared.
 * Observe only, never clear a Canon-owned slot. Keep original pin checks. */
static unsigned jp_route_mask(void)
{
    unsigned mask=0;
    for(unsigned i=0;i<10;i++)if(ram(0xd6f238+i*4))mask|=1u<<i;
    return mask;
}
static unsigned jp_settle_routes(unsigned *log)
{
    unsigned mask=jp_route_mask();
    log[0]=mask;
    unsigned retry=0;
    while(mask && retry<25){
        msleep(10);
        retry++;
        mask=jp_route_mask();
    }
    log[1]=retry;
    log[2]=mask;
    return mask;
}
