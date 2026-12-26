#pragma once
/* Moving film and tape faults for the LCD, drawn on the same 2x2 tiles as the grain.
 * They only add black or white over Canon's picture. Moving the picture itself (weave,
 * line jitter, color bleed) needs another path. Strengths follow motion.py by eye. */
#include "tape_drift.h"
enum { MOTION_OFF, MOTION_8, MOTION_16, MOTION_35, MOTION_VHS, MOTIONS };
enum { TW=2*HWIDTH, TH=2*HHEIGHT, WEAR_MAX=10, SCRATCHES=4 };
/* Tile codes: up to 95 is a faint alpha for grain. 96 to 127 covers more, up to solid. */
enum { FAINT=95, SOLID=127 };
struct motion {
    int kind,wear;
    uint32_t seed;
    uint8_t dirty[TH],drawn[TH];         /* lines to paint now, lines with marks on them */
    int8_t mark[TW*TH];
    struct {int left,x,code;} scratch[SCRATCHES];
    int hair_left,hair_x,hair_y,hair_dx,hair_dy;
    int band_left,band_y,band_step,band_deep,patch,ms;                /* ms: since the last picture, set by the caller */
};
static unsigned roll(struct motion *m,unsigned n) {      /* 0 to n-1 */
    uint32_t s=m->seed;s^=s<<13;s^=s>>17;s^=s<<5;m->seed=s;
    return ((s>>16)*n)>>16;
}
static int one_in(struct motion *m,unsigned n) {return !roll(m,n);}
static void put_mark(struct motion *m,int x,int y,int code) {
    if((unsigned)x>=TW || (unsigned)y>=TH) return;
    m->mark[y*TW+x]=code;
    m->drawn[y]=1;
}
static int solid(int percent) {return FAINT+1+percent*(SOLID-FAINT-1)/100;}
/* A line of tiles with a slowly changing direction. */
static void put_hair(struct motion *m,int x,int y,int dx,int dy,int length,int code) {
    x=x*256+128;y=y*256+128;
    for(int i=0;i<length;i++) {
        put_mark(m,x>>8,y>>8,code);
        x+=dx;y+=dy;
        dx+=(int)roll(m,61)-30;dy+=(int)roll(m,61)-30;
        dx=dx>256?256:dx<-256?-256:dx;dy=dy>256?256:dy<-256?-256:dy;
    }
}
static void put_streak(struct motion *m,int x,int y,int length,int code) {
    int level=(code<0?-code:code)*256,step=(level-FAINT*256)/length,sign=code<0?-1:1;
    for(int i=0;i<length;i++,level-=step) put_mark(m,x+i,y,sign*(level>>8));
}
/* The 4:3 opening of 8 mm and tape: first open tile of a line. The film gate has round corners. */
static int gate_edge(int kind,int y) {
    if(kind!=MOTION_8 && kind!=MOTION_VHS) return 0;
    int edge=(TW-TH*4/3)/2;
    if(kind==MOTION_VHS) return edge;
    enum { ROUND=16 };
    int d=y<ROUND?ROUND-y:y>=TH-ROUND?y-(TH-ROUND)+1:0,in=0;
    while(d && (ROUND-in)*(ROUND-in)+d*d>ROUND*ROUND && in<ROUND) in++;
    return edge+in;
}
static void film_marks(struct motion *m) {
    static const uint8_t dust[]={0,60,20,5},scratch[]={0,24,70,250},white[]={0,15,50,70};
    int k=m->kind;
    /* dust: a new set each time */
    int specks=dust[k]*m->wear/30;                     /* tenths */
    specks=specks/10+((int)roll(m,10)<specks%10);
    for(int n=0;n<specks;n++) {
        int x=roll(m,TW),y=roll(m,TH),sign=roll(m,100)<white[k]?1:-1,code=sign*solid(40+roll(m,60));
        if(one_in(m,8)) put_hair(m,x,y,(int)roll(m,513)-256,(int)roll(m,513)-256,k==MOTION_8?25+roll(m,40):10+roll(m,15),sign*solid(60));
        else {
            put_mark(m,x,y,code);
            for(int i=roll(m,k==MOTION_8?6:3);i>0;i--) put_mark(m,x+(int)roll(m,3)-1,y+(int)roll(m,3)-1,code);
        }
    }
    /* scratches stay for a while and wander */
    for(int i=0;i<SCRATCHES;i++) {
        if(!m->scratch[i].left) {
            if(!m->wear || !one_in(m,scratch[k]*30/m->wear)) continue;
            m->scratch[i].left=4+roll(m,30);
            m->scratch[i].x=roll(m,TW);
            m->scratch[i].code=(roll(m,100)<white[k]?1:-1)*(int)(35+roll(m,55));
        }
        m->scratch[i].left--;
        m->scratch[i].x+=(int)roll(m,3)-1;
        int x=m->scratch[i].x,gap=0;
        for(int y=0;y<TH;y++) {
            if(!(y&31)) {gap=one_in(m,5);x+=one_in(m,4)?(int)roll(m,3)-1:0;}
            if(!gap) put_mark(m,x,y,m->scratch[i].code);
        }
    }
    /* a hair caught in the gate stands still */
    if(!m->hair_left && m->wear && one_in(m,(k==MOTION_8?250:k==MOTION_16?500:2000)*3/m->wear)) {
        m->hair_left=10+roll(m,30);
        m->hair_x=TW/4+roll(m,TW/2);m->hair_y=roll(m,2)?0:TH-1;
        m->hair_dx=(int)roll(m,257)-128;m->hair_dy=m->hair_y?-200:200;
    }
    if(m->hair_left) {
        uint32_t keep=m->seed;
        m->hair_left--;
        m->seed=0x2545f491+m->hair_x;
        put_hair(m,m->hair_x,m->hair_y,m->hair_dx,m->hair_dy,k==MOTION_8?45:20,-solid(90));
        m->seed=keep;
    }
}
/* Causes and numbers: tape_drift.h. */
static void tape_marks(struct motion *m) {
    enum { BAR=7 };
    int edge=gate_edge(MOTION_VHS,0),wide=TW-2*edge,ms=m->ms>0 && m->ms<500?m->ms:80;
    if(roll(m,3)) put_streak(m,edge+roll(m,wide),TH-3,3+roll(m,8),solid(40+roll(m,40)));   /* the heads change over */
    if(m->patch) m->patch--;
    else if(m->wear && one_in(m,90000/ms/m->wear)) m->patch=3+roll(m,1000/ms);
    if(m->wear && one_in(m,(m->patch?1000:25000)/ms/m->wear+1))
        put_streak(m,edge+roll(m,wide),roll(m,TH),3+roll(m,8),(roll(m,4)?1:-1)*solid(50+roll(m,40)));
    /* a bar of bad tracking climbs through the picture; band_y in 1/256 line */
    if(!m->band_left && m->wear>=3 && one_in(m,180000/ms/m->wear)) {
        m->band_left=1;m->band_y=(TH+BAR)*256;m->band_step=tape_cross(roll(m,21));m->band_deep=180;
    }
    if(m->band_left) {
        m->band_deep+=(int)roll(m,121)-60;
        if(m->band_deep<40) m->band_deep=40;
        if(m->band_deep>256) m->band_deep=256;
        for(int d=-BAR;d<BAR;d++) {
            int lost=(BAR-(d<0?-d:d))*m->band_deep/BAR,x=edge+roll(m,wide);
            lost=(lost*lost>>8)*(int)roll(m,257)>>8;
            for(int n=lost*(int)roll(m,257)*(5+m->wear)/(256*70);n>0;n--) {
                put_streak(m,x,(m->band_y>>8)+d,2+roll(m,7),(roll(m,4)?1:-1)*solid(35+roll(m,55)));x+=3+roll(m,60);
            }
        }
        m->band_y-=TH*256*ms/m->band_step;
        if(m->band_y<-BAR*256) m->band_left=0;
    }
}
/* Marks for the next picture. Lines that had some, or get some, are painted again. */
static void motion_step(struct motion *m,int kind,int wear) {
    int all=kind!=m->kind;
    if(!m->seed) m->seed=0x1d872b41;
    if(all) {
        uint32_t seed=m->seed;int ms=m->ms;
        memset(m,0,sizeof(*m));
        m->seed=seed;m->kind=kind;m->ms=ms;
    }
    m->wear=wear<0?0:wear>WEAR_MAX?WEAR_MAX:wear;
    for(int y=0;y<TH;y++) {
        m->dirty[y]=all || m->drawn[y];
        if(m->drawn[y]) memset(m->mark+y*TW,0,TW);
        m->drawn[y]=0;
    }
    if(kind==MOTION_VHS) tape_marks(m);
    else if(kind!=MOTION_OFF) film_marks(m);
    for(int y=0;y<TH;y++) {
        if(m->drawn[y]) m->dirty[y]=1;
        if(!m->dirty[y]) continue;
        int edge=gate_edge(kind,y);
        if(edge) {memset(m->mark+y*TW,-SOLID,edge);memset(m->mark+(y+1)*TW-edge,-SOLID,edge);}
    }
}
/* Grain on the LCD tiles, against the 1:1 photo view of grain.h. A tile covers 13 um of
 * 8 mm film, 23 of 16 mm and 49 of 35 mm: more film under a tile evens the grain out. */
static int motion_grain(int kind,int grain,int wear) {
    static const uint8_t scale[]={100,80,61,34};
    if(kind==MOTION_VHS) return 8+wear*2;
    return kind==MOTION_OFF?grain:((grain?grain:10)*scale[kind]+50)/100;
}
