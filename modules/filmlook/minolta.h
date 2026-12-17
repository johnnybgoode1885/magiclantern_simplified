#pragma once
/* Original, hand-tuned display RGB mixes in thousandths. Row sums set
 * neutral balance. The IR mix only approximates a filtered B&W print. */
static const struct minolta_style { const char *name; int16_t mix[9]; } minolta_styles[] = {
    {"Minolta 7D Natural",  {1060,-18,-12, -24,1040,-11,  5, 24, 941}},
    {"Minolta 7D Natural+", {1210,-130,-45, -66,1110,-42, -25,-110,1100}},
    {"Minolta 5D",          {1020, 32, -5,  10, 985,  5, 12, 60, 880}},
    {"Minolta DiMAGE A2",   {1095,-95,-15, -45,1080,-30, -45,-62,1140}},
    {"Minolta Rokkor",      { 938,105, 25,  38, 933, 25, 38,105, 770}},
    {"Konica Centuria 200", {1100,-70,  5, -40,1075,-10, -54, 55, 986}},
    {"Konica VX 400",       { 950, 30, 18, -18, 998, 40, 16, 85, 975}},
    {"Konica Infrared 750", { 530,550,-80, 530, 550,-80,530,550, -80}},
};
enum { MINOLTA_COUNT=sizeof(minolta_styles)/sizeof(*minolta_styles) };

static void minolta_table(unsigned index, unsigned char out[729][3])
{
    const int16_t *m=minolta_styles[index].mix;
    for(int i=0;i<729;i++) {
        int r=i%9, g=i/9%9, b=i/81;
        for(int j=0;j<3;j++) {
            int v=r*m[3*j]+g*m[3*j+1]+b*m[3*j+2];
            out[i][j]=clamp8((v*255+4000)/8000);
        }
    }
}
