/* All CPU pointers use the uncached alias of the private grant. */
static volatile uint32_t *configure(uint32_t B,uint32_t input,uint32_t output){
    volatile uint32_t *param=U(B), *rsc=U(B+0x100), *args=U(B+0x200);
    volatile uint32_t *list=U(B+0xc00), *degeen=U(B+0x400), *twain=U(B+0x800);
    memset((void *)(uintptr_t)B,0,4096);
    param[0]=4248;param[1]=param[2]=param[10]=4096;
    param[5]=param[11]=880;param[12]=1;
    param[13]=B+0x300;param[14]=B+0xc00;
    param[15]=(input&0x3fffffff)+112;param[16]=(B&0x3fffffff)+0x1000;
    list[0]=output&0x3fffffff;list[1]=OUTMAX;
    volatile uint32_t *locks=U(B+0xd00);locks[0]=0x10012;locks[1]=6;locks[2]=12;
    for(unsigned i=0;i<9;i++)locks[3+i]=U(0xfedf1ac0)[i];
    rsc[0]=B+0xd00;rsc[1]=16;
    for(unsigned i=0;i<4;i++)locks[12+i]=extra[i];
    volatile uint32_t *maps=U(B+0xe00);
    for(unsigned i=0;i<8;i++)maps[i]=U(0xfedf6948)[i];
    for(unsigned i=0;i<20;i++)maps[8+i]=U(0xfedf1ae4)[i];
    rsc[5]=B+0xe00;rsc[6]=14;rsc[7]=44;rsc[8]=6;rsc[9]=12;
    for(int i=0;i<4;i++){
        degeen[4+i]=0x200;degeen[20+i]=0x3fff;
        twain[i]=0x400;twain[8+i]=0x80;
    }
    twain[13]=0x80;twain[14]=0x3fff;
    args[0]=B;args[1]=B+0x100;args[2]=B+0x400;args[3]=B+0x800;
    return args;
}
