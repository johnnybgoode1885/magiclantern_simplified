#ifndef LJ_GRADE_H
#define LJ_GRADE_H
/* Display-only. Values are in 14-bit reference units. */
struct play_grade { int ev,wb,look,red,blue; };
static inline unsigned grade_sample(int v)
{
    return v<=0 ? 2048 : v>=14335 ? 16383 : 2048+v;
}
static inline uint8_t grade_pixel(struct play_grade g,unsigned r,unsigned green,unsigned b,
                                 unsigned x,unsigned y,unsigned frame)
{
    static const int gain[]={64,128,256,512,1024};
    int scale=g.ev>=-2 && g.ev<=2 ? gain[g.ev+2] : 256;
    int a=(((int)r-2048)*scale)/256;
    int m=(((int)green-2048)*scale)/256;
    int c=(((int)b-2048)*scale)/256;
    if (g.wb==1) { a=a*3/4; c=c*3/2; } /* tungsten */
    if (g.wb==2) { a=a*5/4; c=c*7/8; }
    if (g.wb==3) { a=a*(16+g.red)/16; c=c*(16+g.blue)/16; }
    if (g.look)
    {
        /* Filmlook-style saturation and channel offsets. Mix after
         * applying the preview's implicit red and blue gains. */
        int l=(4*a+6*m+2*c)/11;
        unsigned h=(x*73856093u)^(y*19349663u)^(frame*83492791u);
        h=(h^(h>>16))*0x45d9f3bu;
        int grain=((int)((h>>24)&255)-128)*(g.look==1?3:1);
        if (g.look==1)
        {
            int v=l+grain;
            unsigned mono=review_tone(grade_sample(v),4);
            return 38+(mono*41+127)/255;
        }
        if (g.look==2) { a=(a*3+l)/4; m=(m*3+l)/4; c=c*3/4+120; }
        if (g.look==3) { a=a*3/4+40; m=m*9/8; c=c*5/4+140; }
        a+=grain/2; m+=grain; c+=grain*2/3;
    }
    return review_color(grade_sample(a),grade_sample(m),grade_sample(c),x,y);
}
#endif
