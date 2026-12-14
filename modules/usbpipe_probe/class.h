/* SS class setup is decoded by Canon before the ISR invokes this handler.
 * Defer semaphore-taking control transfers to the owner task. */
static volatile unsigned class_pending;
static void class_ready(uint32_t owner, uint32_t token)
{
    (void)token;
    const volatile uint32_t *s=(const volatile uint32_t *)(uintptr_t)(owner+40);
    if(s[0]!=1 || s[1]!=1 || (s[3]&0xffff0000) || (s[4]&65535))
        class_pending=3;
    else if(s[2]==1 && (s[3]&255)==254 && s[4]==65536)
        class_pending=1;
    else if(!s[2] && (s[3]&255)==255 && !s[4])
        class_pending=2;
    else class_pending=3;
}
static int serve_class(struct bot *b,uint8_t *dma)
{
    unsigned request=class_pending,done=0;
    class_pending=0;
#ifndef DISK_FIXTURE
    int (*write_ep0)(unsigned,void*,unsigned,unsigned*)=(void*)0xfe33e3b7;
    int (*status)(unsigned)=(void*)0xfe33e413;
    int (*stall_ep0)(unsigned)=(void*)0xfe33e3eb;
#endif
    if(request==1)
    {
        const uint8_t setup[8]={0xa1,254,0,0,0,0,1,0};
        if(bot_class(b,setup,dma)!=1)return 0;
#ifdef USB_MAX_LUN
        dma[0]=USB_MAX_LUN;
#endif
        return !write_ep0(0x98b8,dma,1,&done) && done==1;
    }
    if(request==2)
    {
        received=0;
        bot_reset(b);
        return !status(0x98b8);
    }
    stall_ep0(0x98b8);
    return 0;
}
