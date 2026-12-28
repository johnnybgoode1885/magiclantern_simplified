#pragma once
/* Film past its date. Two things happen to each color layer: background
 * radiation and heat expose it a little (fog), and it loses speed. In linear
 * light that is out = in * speed + fog, so shadows turn milky and take the
 * color of the layers that fog most, while light tones take the color of the
 * layers that kept most speed. SOURCES.md lists what is measured (layer order,
 * one stop per decade) and what follows reports or is a guess (everything
 * per stock except Centuria Super 200, which follows real scans, and Ektar). Exposure is assumed to be corrected for the average loss.
 *
 * One menu step is one year at room temperature. */
enum { EXPIRED_MAX=30, AGE_NODES=33, HAZE_MAX=20, HAZE_STEP=50 };    /* half a percent of white */
struct aging { int16_t fog[3],speed[3]; };    /* per decade: 1/10000 of white, 1/1000 */
enum { ANY_FILM, KODAK_FILM, FUJI_FILM, KONICA_FILM, SLIDE_FILM, GRAY_FILM, EKTAR_FILM };
static const struct aging aging[]={
    [ANY_FILM]   ={{138,150,163},{ 20,-10,-15}},  /* layer order from US4962015 */
    [KODAK_FILM] ={{190,110,150},{ 20,-15,-45}},  /* magenta and yellow */
    [FUJI_FILM]  ={{ 70, 85, 40},{-45, 10,-10}},  /* weak fog, from an NPS 160 strip; tint from reports */
    /* Fitted to lab scans of one Centuria Super 200 roll, about 17 years past
     * its date: green shadows, magenta light tones.
     * Unexposed film has red 3, but the darkest parts of normal photos 11:
     * that is the 12 here. */
    [KONICA_FILM]={{ 12,301, 94},{-20,-371,-169}},
    [SLIDE_FILM] ={{140, 80,130},{  5,-35,  0}},  /* magenta, weaker black */
    [GRAY_FILM]  ={{120,120,120},{-10,-10,-10}},
    /* Calculated: Kodak's radiation tests sent through Ektar's own curves and dyes. */
    [EKTAR_FILM] ={{108,183,108},{ 13,-29, 16}},
};
/* First match wins. Rate in percent of an ISO 400 color negative film. */
static const struct { const char *part; uint8_t kind,rate; } stock_aging[]={
    {"Centuria",KONICA_FILM,100},{"VX 400",KONICA_FILM,75},{"Infrared",GRAY_FILM,150},{"Minolta",KONICA_FILM,100},
    {"Portra 160",KODAK_FILM,40},{"Portra 400",KODAK_FILM,60},{"Portra 800",KODAK_FILM,90},
    {"Gold",KODAK_FILM,80},{"Ultra Max",KODAK_FILM,100},{"Color Plus",KODAK_FILM,80},{"Ektar",EKTAR_FILM,100},
    {"500T",KODAK_FILM,110},{"200T",KODAK_FILM,80},{"250D",KODAK_FILM,90},{"50D",KODAK_FILM,50},{"800T",KODAK_FILM,130},
    {"Reala",FUJI_FILM,60},{"Superia",FUJI_FILM,100},{"C200",FUJI_FILM,80},{"Natura 1600",FUJI_FILM,180},{"400H",FUJI_FILM,80},
    {"Nostalgic Neg",FUJI_FILM,90},{"Classic Neg",FUJI_FILM,100},{"Pro Neg",FUJI_FILM,60},
    {"Velvia",SLIDE_FILM,70},{"Provia",SLIDE_FILM,80},{"Astia",SLIDE_FILM,80},{"Fortia",SLIDE_FILM,70},
    {"Ektachrome",SLIDE_FILM,80},{"Kodachrome",SLIDE_FILM,50},
    {"Delta 3200",GRAY_FILM,200},{"Pan F",GRAY_FILM,60},{"FP4",GRAY_FILM,60},{"Delta 100",GRAY_FILM,60},
};
static int has_part(const char *s,const char *part) {
    for(;*s;s++) {
        int i=0;
        while(part[i] && s[i]==part[i]) i++;
        if(!part[i]) return 1;
    }
    return 0;
}
/* Row in stock_aging, or -1 for the general case. */
static int aging_row(const char *name) {
    for(unsigned i=0;i<sizeof(stock_aging)/sizeof(*stock_aging);i++) if(has_part(name,stock_aging[i].part)) return i;
    return -1;
}
static unsigned root(unsigned v) {
    unsigned r=0;
    for(unsigned bit=1u<<15;bit;bit>>=1) if((r+bit)*(r+bit)<=v) r+=bit;
    return r;
}
static const struct aging *aging_of(const char *name,int gray,int years,int *age) {
    int row=aging_row(name),kind=ANY_FILM,rate=100;
    if(row>=0) {kind=stock_aging[row].kind;rate=stock_aging[row].rate;}
    if(gray) kind=GRAY_FILM;
    *age=years*rate;                  /* 1000 is a decade */
    return aging+kind;
}
/* The haze this film has at this age: its average fog, in steps. */
static int own_haze(const char *name,int gray,int years) {
    int age;const struct aging *a=aging_of(name,gray,years,&age);
    int steps=((a->fog[0]+a->fog[1]+a->fog[2])/3*age/1000+HAZE_STEP/2)/HAZE_STEP;
    return steps>HAZE_MAX?HAZE_MAX:steps;
}
/* One curve per channel, 0 to 512 in and out. At its own haze the film keeps
 * its exact fog. Less haze scales that down. More adds light, half neutral and
 * half in the color of the fog, or all neutral on fresh film. */
static void age_curves(int16_t curve[3][AGE_NODES],const char *name,int gray,int years,int haze) {
    int age,lifts[3],own=own_haze(name,gray,years);
    const struct aging *a=aging_of(name,gray,years,&age);
    int mean=(a->fog[0]+a->fog[1]+a->fog[2])/3;
    for(int c=0;c<3;c++) {
        lifts[c]=a->fog[c]*age/1000;
        if(haze<own) lifts[c]=lifts[c]*haze/own;
        else lifts[c]+=(haze-own)*HAZE_STEP*(years?mean+a->fog[c]:2*mean)/(2*mean);
    }
    int fog=(lifts[0]+lifts[1]+lifts[2])/3;
    for(int c=0;c<3;c++) for(int i=0;i<AGE_NODES;i++) {
        int x=16*i,s=a->speed[c]*age/1000,speed=s<0?1000000/(1000-s):1000+s,lift=lifts[c];
        unsigned light=(unsigned)(x*x)/8*speed/125+(unsigned)lift*16384/625;
        unsigned v=root(light/(10000+fog)*10000+light%(10000+fog)*10000/(10000+fog));
        curve[c][i]=v>512?512:v;
    }
}
static int aged(const int16_t *curve,int x) {
    if(x<=0) return curve[0];
    if(x>=512) return curve[AGE_NODES-1];
    int i=x>>4,f=x&15;
    return curve[i]+((curve[i+1]-curve[i])*f+8)/16;
}
