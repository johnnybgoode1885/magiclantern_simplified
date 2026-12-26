#include "canon_ae.h"
/* 5D4.133 Canon controls. Shared with the ARM property/RTC fixture. */
static const struct { const char *name; unsigned id; } canon_styles[] = {
    {"Standard",129}, {"Portrait",130}, {"Landscape",131}, {"Neutral",132},
    {"Faithful",133}, {"Monochrome",134}, {"Auto",135}, {"Fine Detail",136},
    {"UserDef1",33}, {"UserDef2",34}, {"UserDef3",35}, {NULL,0}
};

static const char *canon_style_name(unsigned id)
{
    for (int i=0; canon_styles[i].name; i++)
        if (canon_styles[i].id == id) return canon_styles[i].name;
    return NULL;
}

static int canon_calendar(const char *s, struct tm *t)
{
    const char *pattern = "0000-00-00T00:00:00";
    int n[6] = {0}, j = 0;
    static const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    for (int i=0; pattern[i]; i++) {
        if (pattern[i] != '0') {
            if (s[i] != pattern[i]) return -1;
            j++;
        } else {
            if (s[i] < '0' || s[i] > '9') return -1;
            n[j] = 10*n[j] + s[i]-'0';
        }
    }
    if (s[19] || n[0]<2020 || n[0]>2099 || n[1]<1 || n[1]>12 ||
        n[2]<1 || n[2]>days[n[1]-1]+(n[1]==2 && n[0]%4==0) ||
        n[3]>23 || n[4]>59 || n[5]>59) return -1;
    t->tm_year=n[0]-1900; t->tm_mon=n[1]-1; t->tm_mday=n[2];
    t->tm_hour=n[3]; t->tm_min=n[4]; t->tm_sec=n[5];
    return 0;
}

/* 1 means this key belongs to the original setter dispatch. */
static int canon_extra_set(const char *key, const char *s)
{
    static const char *fields[] = {"picture_style_contrast","picture_style_sharpness",
        "picture_style_saturation","picture_style_color_tone"};
    int32_t v;
    if (!strcmp(key,"clock")) {
        struct tm t = {0};
        if (canon_calendar(s,&t)) return -1;
        return canon_set_rtc(&t);
    }
    if (!strcmp(key,"picture_style")) {
        for (int i=0; canon_styles[i].name; i++)
            if (!strcmp(s,canon_styles[i].name))
                return canon_scalar(PROP_PICTURE_STYLE,canon_styles[i].id);
        return -1;
    }
    if (!strcmp(key,"movie_audio")) {
        if (!is_movie_mode() || sound_recording_mode<1 || sound_recording_mode>3) return -1;
        if (!strcmp(s,"off")) v=1;
        else if (!strcmp(s,"on")) v=sound_recording_mode==3 ? 3 : 2;
        else return -1;
        return canon_scalar(PROP_MOVIE_SOUND_RECORD,v);
    }
    if (mcp_parse_i32(s,&v)<0) return 1;
    for (int i=0; i<4; i++) if (!strcmp(key,fields[i])) {
        if (i==1 ? (v<0 || v>7) : (v< -4 || v>4)) return -1;
        return canon_style_edit(i,v);
    }
    if (!strcmp(key,"exposure_compensation")) {
        int limit = lv || is_movie_mode() ? 24 : 40;
        if (!canon_ae_valid(v, limit)) return -1;
        return canon_scalar(PROP_AE,v);
    }
    if (!strcmp(key,"drive")) {
        if (v!=0 && v!=4 && v!=5 && v!=16 && v!=17 && v!=19 && v!=20) return -1;
        return canon_scalar(PROP_DRIVE,v);
    }
    if (!strcmp(key,"af_mode")) {
        unsigned first=af_mode & 255;
        if (is_movie_mode() || first>2 || v<0 || v>2) return -1;
        return canon_scalar(PROP_AF_MODE,first | (v<<8));
    }
    if (!strcmp(key,"metering")) {
        if (v!=1 && v!=3 && v!=4 && v!=5) return -1;
        return canon_scalar(PROP_METERING_MODE,v);
    }
    if (!strcmp(key,"exposure_simulation")) {
        if (is_movie_mode() || (v!=0 && v!=1 && v!=3)) return -1;
        return canon_scalar(PROP_LIVE_VIEW_VIEWTYPE,v);
    }
    return 1;
}
