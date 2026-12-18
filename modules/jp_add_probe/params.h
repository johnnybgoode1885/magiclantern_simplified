/* First input contiguous zero, second is a crop in the parked RAW14 frame.
 * Canon AddSubPath. Output grant with 16 bit containers. */
static void make_params(unsigned *p,unsigned h,unsigned zero_addr,unsigned dst){
    for(unsigned i=0;i<23;i++)p[i]=0;
    p[1]=4096;p[2]=h;
    p[3]=p[4]=266;
    p[6]=0u-7434*(h-1);
    p[8]=p[9]=7168;p[11]=h-1;
    p[15]=1024;p[19]=1;
    p[20]=zero_addr;p[21]=0x46234710;p[22]=dst;
}
