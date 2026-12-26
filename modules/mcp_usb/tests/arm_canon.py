"""Run the actual 5D4 write paths with simulated Canon delivery under qemu-arm."""
from pathlib import Path
import tempfile
import subprocess

ml = Path(__file__).resolve().parents[3]
mcp = ml / "modules/mcp_usb"

def extract(path, start):
    text = path.read_text()
    begin = text.index(start)
    return text[begin:text.index("\n}", begin)+2] + "\n"

code = r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
''' + extract(ml/'src/dryos.h','struct tm {') + r''';
#define RECORDING 0
#define MCP_SETTING_UNKNOWN (-3)
#define PROP_AE 0x80000008
#define PROP_METERING_MODE 0x80000002
#define PROP_DRIVE 0x80000003
#define PROP_AF_MODE 0x80000004
#define PROP_LIVE_VIEW_VIEWTYPE 0x80000034
#define PROP_MOVIE_SOUND_RECORD 0x205000e
#define PROP_PICTURE_STYLE 0x80000028
'''
props = (ml/"src/property.h").read_text()
code += props[props.index("#define PROP_PICSTYLE_SETTINGS_STANDARD   0x02060001"):props.index("#if defined(CONFIG_DIGIC_VI)",props.index("#define PROP_PICSTYLE_SETTINGS_STANDARD   0x02060001"))]
code += r'''
#define PROP_PICSTYLE_SETTINGS_FINEDETAIL 0x02060026
#define NUM_PICSTYLES 11
#define MONO 7
#define get_picstyle_ID(i) 129
#define get_picstyle_prop_ID(i) PROP_PICSTYLE_SETTINGS_STANDARD
#define streq(a,b) 0
#define msleep(n) ((void)0)
#define prop_reset_ack(p) ((void)0)
#define prop_get_ack(p) echo
#define prop_get_prop_len(p) size
#define is_movie_mode() movie
static int size=4, echo=1, calls, movie, lv, sound_recording_mode=1, af_mode=1;
static unsigned last;
static int32_t word;
static struct { unsigned picstyle,raw_picstyle; } lens_info={0,129};
static unsigned picstyle_settings_prop_sizes[11]={32};
'''
style=(ml/"src/picstyle.c").read_text().split("#elif NUM_PICSTYLE_SLIDERS == 6")[1]
code += style[:style.index('SIZE_CHECK_STRUCT')]
code += r'''
static struct picstyle_settings_prop_struct picstyle_settings[11];
void _prop_request_change(unsigned p, const void *data, size_t len) {
    calls++; last=p; word=0;
    if(len<=4) memcpy(&word,data,len);
    else if(echo==1) memcpy(picstyle_settings,data,len);
}
static struct tm clock_value;
static int bad_rom;
static int rom_matches(unsigned addr,const uint8_t *code,int len)
{
    return !bad_rom && addr && code && len>0;
}
static int fixture_zone(void){return 17;}
static int fixture_dst(void){return 1;}
static int fixture_offset(int zone){return zone==17 ? 60 : -1;}
static int fixture_set(struct tm *t,int zone,int offset,int dst){
    calls++; clock_value=*t;
    return zone!=17 || offset!=60 || dst!=1;
}
'''
for file, name in [(mcp/"jsonrpc.c","int mcp_parse_i32("),
                   (ml/"src/property.c","int ml_5d4_control_write("),
                   (ml/"src/picstyle.c","int ml_5d4_style_edit("),
                   (mcp/"platform_ml.c","static int canon_scalar(")]:
    code += extract(file,name)
rtc = extract(mcp/"platform_ml.c","static int canon_set_rtc(")
for addr, hook in [("0xfe4b160f","fixture_zone"),("0xfe4b1629","fixture_dst"),
                   ("0xfe5f4523","fixture_offset"),("0xfe5f3d81","fixture_set")]:
    assert rtc.count(addr)==1
    rtc = rtc.replace(addr,hook)
code += rtc
code += r'''
#define canon_style_edit ml_5d4_style_edit
#include "canon_extra.h"
#define CHECK(x) do { if (!(x)) return __LINE__ % 250 + 1; } while(0)
#define SET(k,s) canon_extra_set(#k,s)
static int run(void) {
    CHECK(!SET(exposure_compensation,"-5") && word==-5 && last==PROP_AE);
    CHECK(!SET(drive,"19") && word==19 && last==PROP_DRIVE);
    CHECK(!SET(metering,"4") && word==4 && last==PROP_METERING_MODE);
    CHECK(!SET(exposure_simulation,"3") && word==3 && last==PROP_LIVE_VIEW_VIEWTYPE);
    CHECK(!SET(picture_style,"Fine Detail") && word==136 && !strcmp(canon_style_name(word),"Fine Detail"));
    movie=1;
    CHECK(!SET(movie_audio,"on") && word==2 && last==PROP_MOVIE_SOUND_RECORD);
    CHECK(SET(exposure_simulation,"0")<0 && SET(exposure_compensation,"32")<0);
    movie=0;
    CHECK(SET(af_mode,"2")<0);
    size=2;
    CHECK(!SET(af_mode,"2") && word==0x201 && last==PROP_AF_MODE);
    af_mode=3;
    CHECK(SET(af_mode,"0")<0);
    size=32;
    picstyle_settings[0].off_0x14=0xabcdef;
    CHECK(!SET(picture_style_sharpness,"7"));
    CHECK(!SET(picture_style_contrast,"-4"));
    CHECK(!SET(picture_style_saturation,"3"));
    CHECK(!SET(picture_style_color_tone,"2"));
    CHECK(!SET(clock,"2028-02-29T23:59:58") && clock_value.tm_year==128 &&
          clock_value.tm_mon==1 && clock_value.tm_mday==29 && clock_value.tm_hour==23 &&
          clock_value.tm_min==59 && clock_value.tm_sec==58);
    CHECK(calls==12);
    bad_rom=1;
    CHECK(SET(clock,"2028-02-29T23:59:58")<0 && calls==12);
    bad_rom=0;
    CHECK(SET(clock,"2027-02-29T23:59:58")<0 && SET(clock,"2028-02-29T24:00:00")<0 &&
          SET(clock,"2028-02-29T23:59:58Z")<0 && SET(clock,"")<0);
    CHECK(SET(drive,"6")<0 && SET(metering,"2")<0 && SET(exposure_compensation,"1")<0);
    CHECK(SET(picture_style,"unknown")<0 && SET(picture_style_sharpness,"8")<0);
    CHECK(SET(movie_audio,"on")<0 && SET(exposure_simulation,"2")<0 && calls==12);
    echo=0;
    CHECK(SET(picture_style_contrast,"0")==-3);
    echo=2;
    CHECK(SET(picture_style_contrast,"1")==-3);
    struct picstyle_settings_prop_struct p=picstyle_settings[0];
    CHECK(p.sharpness==7 && p.contrast==-4 && p.saturation==3 && p.color_tone==2 && p.off_0x14==0xabcdef);
    return 0;
}
void _start(void) {
    register int result asm("r0")=run();
    register int exit_nr asm("r7")=1;
    asm volatile("svc 0" :: "r"(result),"r"(exit_nr):"memory");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp)/'canon.c'
    src.write_text(code)
    binary = Path(tmp)/'canon'
    subprocess.run(['arm-none-eabi-gcc','-I',mcp,'-Os','-marm','-march=armv5te',
                    '-nostartfiles','-Wl,-e,_start',src,'-o',binary],check=True)
    rc = subprocess.run(['qemu-arm','-cpu','cortex-r5',binary],timeout=5).returncode
    if rc:
        raise SystemExit(f'ARM fixture failed {rc}: '+str([s for i,s in enumerate(code.splitlines(),1) if i%250+1==rc]))
    print("ARM QEMU passed all 12 Canon writes, rejection, timeout and mismatched delivery")
