/* Sample the indexed overlay and its 5D4 RGBA destination. No writes
 * to either buffer. Skip busy compositor, changed geometry and HDMI. */
static unsigned samples[32][4], nr;
#ifndef MENU_TEST
extern struct semaphore *winsys_sem;
extern int zebra_should_run(void);
extern unsigned indexed2rgb(unsigned char);
extern struct surface5d4 {
    unsigned signature;
    unsigned *bitmap;
    void *opacity;
    unsigned flags,width,height;
} *rgb_vram_info;
#endif
static void red_scan(const unsigned char *p,const unsigned *q,unsigned red,unsigned gates){
 if(nr>=32)return;
 unsigned *s=samples[nr++];
 s[3]=gates;
 for(unsigned y=0;y<480;y+=4){
  unsigned a=0,b=0;
  for(unsigned x=0;x<720;x+=8){
   a+=p[y*960+x]==8;
   b+=q && q[y*960+x]==red;
  }
  if(a>=3){
   if(!s[0])s[0]=y+1;
   s[0]=(s[0]&1023)|((y+1)<<10)|((s[0]>>20>a?s[0]>>20:a)<<20);
   s[2]+=1;
  }
  if(b>=3){
   if(!s[1])s[1]=y+1;
   s[1]=(s[1]&1023)|((y+1)<<10)|((s[1]>>20>b?s[1]>>20:b)<<20);
   s[2]+=65536;
  }
 }
}
static void capture_red(void){
#ifndef MENU_TEST
 if(nr>=32 || hdmi_code || !display_is_on() || gui_menu_shown() || !bmp_vram())return;
 unsigned gate=!!zebra_should_run();
 unsigned red=indexed2rgb(8);
 const unsigned char *p=bmp_vram();
 struct semaphore *sem=winsys_sem;
 if(!sem || take_semaphore(sem,1))return;
 struct surface5d4 *a=rgb_vram_info;
 unsigned w=a?a->width:0,h=a?a->height:0;
 unsigned *q=a && w==960 && h==540 ? a->bitmap : 0;
 red_scan(p,q?q+30*960+120:0,red,gate|(!!q<<1)|((w&4095)<<4)|((h&4095)<<16));
 give_semaphore(sem);
#endif
}
