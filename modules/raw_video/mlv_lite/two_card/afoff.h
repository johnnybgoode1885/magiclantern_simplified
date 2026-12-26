/* Switches the Dual Pixel AF read off in this module's own copy of the 4K sensor list. RAM only.
 * AFP selects the register set: 0 leaves the list alone, 1 and 2 are the smallest sets, 5 to 10
 * also move the AF and image start words. 10, the one in use, sets bit 19 of 6C too, in the list
 * and in the ISO banks. Timing words are start << 11 | end, in units of two clocks. */
#ifndef AFP
#define AFP 1
#endif
_Static_assert((AFP>=0&&AFP<=2)||(AFP>=5&&AFP<=10),"preset");
enum { NEVER=0x3fffff };
static int afset(uint32_t *l,unsigned n,unsigned swap,unsigned make,unsigned reg,uint32_t stock,uint32_t want)
{
    uint32_t *p=find(l,n,swap,reg);
    if(!p)return 0;
    uint32_t v=swap?halves(*p):*p,x=v&0x3fffff;
    if(!make)return x==want;
    if(x!=stock)return 0;
    v=reg<<22|want;
    *p=swap?halves(v):v;
    return 1;
}
static int afoff(uint32_t *l,unsigned n,unsigned swap,unsigned make)
{
    if(!AFP)return 1;
    if(swap)return afset(l,n,1,make,0x127,0x115ab2,NEVER)&&(AFP!=10||afset(l,n,1,make,0x6c,0,0x080000));
    if(AFP>=5){
        static const uint32_t r[][3]={{0x53,0x0102be,AFP==7?0x0101ec:AFP==8?0x0002be:AFP==5?0x0102be:0x0001ec},{0x5b,0x0b610f,NEVER},{0x5c,0x13e0b2,0x0d517f},
            {0x5d,0x0868b0,0x3ff97d},{0x60,0x010154,0x000fff},{0xda,0x0efa06,NEVER},{0xdc,NEVER,0x086934},
            {0xde,0x0efa06,NEVER},{0xe0,0x0efa06,0x086934},{0xfe,0x1149da,NEVER},{0x127,0x115ab2,NEVER},
            {0xd3,0x000007,0x000008},{0xd4,0x004008,0x004809}};
        if(AFP==10&&!afset(l,n,0,make,0x6c,0,0x080000))return 0;
        if(AFP==9&&!afset(l,n,0,make,0xa9,0x0b9972,0x0508a0))return 0;
        for(unsigned i=0;i<sizeof(r)/sizeof(r[0])-(AFP==6||AFP==9||AFP==10?0:2);i++) /* 5, 7 and 8 leave D3 and D4 stock */
            if(!afset(l,n,0,make,r[i][0],r[i][1],r[i][2]))return 0;
        return 1;
    }
    uint32_t d8;
    {uint32_t *p=find(l,n,0,0xd8);if(!p)return 0;d8=*p&0x3fffff;if(d8!=0x86934)return 0;}
    int ok=afset(l,n,0,make,0x5b,0xb610f,NEVER)&&afset(l,n,0,make,0x5d,0x868b0,0x3ff8b0)&&
        afset(l,n,0,make,0xda,0xefa06,NEVER)&&afset(l,n,0,make,0xde,0xefa06,NEVER)&&
        afset(l,n,0,make,0x127,0x115ab2,NEVER)&&afset(l,n,0,make,0xdc,NEVER,d8);
    if(ok&&AFP==2)ok=afset(l,n,0,make,0xe0,0xefa06,d8);
    return ok;
}
