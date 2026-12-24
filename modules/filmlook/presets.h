#pragma once
#include "grain.h"
/* What each stock does by itself, in slider steps. Picking a stock moves the
 * sliders here. The table already holds the look, so at these positions
 * nothing is added. Moving a slider changes the picture from there. */
struct own { int warmth,saturation,contrast,gray; };
static int step_limit(int v) {return v<-5?-5:v>5?5:v;}
static int spread(const int x[3]) {
    int low=x[0],high=x[0];
    for(int c=1;c<3;c++) {if(x[c]<low) low=x[c];if(x[c]>high) high=x[c];}
    return high-low;
}
static int nearest(int a,int b) {return (a+(a<0?-b/2:b/2))/b;}
/* From the stock's own step to the wanted one, as a change in 64ths. */
static int gain(int want,int own) {return 64*(8+want)/(8+own)-64;}
/* Midtone colors on a 9-point grid, against neutral at the same level. */
static struct own measure(struct lut lut) {
    int in=0,out=0,warm=0,color=0;
    for(int r=2;r<=6;r++) for(int g=2;g<=6;g++) for(int b=2;b<=6;b++) {
        int x[3]={r*255/8,g*255/8,b*255/8},y=(r+g+b)/3*255/8,o[3];
        uint32_t p=grade(lut,x[0],x[1],x[2],256),q=grade(lut,y,y,y,256);
        for(int c=0;c<3;c++) o[c]=(int)((p>>(16-8*c))&255)-(int)((q>>(16-8*c))&255);
        in+=spread(x);out+=spread(o);
        int whole[3]={(p>>16)&255,(p>>8)&255,p&255};
        color+=spread(whole);
        if(r==g && g==b) warm+=whole[0]-whole[2];
    }
    /* Gray slope around the middle: levels 3 and 5 of 0 to 8. */
    int gray[2];
    for(int i=0;i<2;i++) {
        int v=(3+2*i)*255/8;
        uint32_t p=grade(lut,v,v,v,256);
        gray[i]=77*((p>>16)&255)+150*((p>>8)&255)+29*(p&255);
    }
    int rise=gray[1]-gray[0],flat=(5*255/8-3*255/8)*256;
    /* One warmth step moves red and blue apart by 8. One saturation
     * or contrast step is 1/8. */
    return (struct own){step_limit(nearest(warm,5*8)),step_limit(nearest(8*(out-in),in)),
        step_limit(nearest(8*(rise-flat),flat)),color<125*3};
}

/* M-Film films.py and filmluts.py: 0.1 to 0.2 Low, 0.3 Medium, 0.4 High. The Sony recipes
 * carry no halation, so the same film gets the M-Film level. */
static int stock_halation(int i) {
    static const struct {const char *name;int level;} same[]={
        {"Cinestill 800T",3},{"Kodak Portra 400",3},{"Fuji Superia 400",3},
        {"Kodak Gold 200",2},{"Kodak Ektar 100",1},{"Kodak Tri-X 400",1},{"Ilford HP5",1},{"Kodachrome 64",1},
    };
    if(i<STOCKS) return stocks[i].halation;
    if(i<STOCKS+SONY) for(unsigned n=0;n<sizeof(same)/sizeof(*same);n++)
        if(!strcmp(recipes[i-STOCKS].name,same[n].name)) return same[n].level;
    if(i>=STOCKS+SONY && i<STOCKS+SONY+LUTS && has_part(film_luts[i-STOCKS-SONY].name,"Ektar")) return 1;
    return 0;
}
