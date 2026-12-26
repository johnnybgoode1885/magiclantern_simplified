/* Included by check_recording.py around the actual 5D4 ADC, ring and AUDF
 * code. The emulated DMA addresses below are offsets into a fixture. */
#include <string.h>
#include "pcm_monitor.h"
#define LJ_STEREO_TEST
#define RECORDING_H264 canon_busy
static unsigned canon_busy;
#define MIN(a,b) ((a)<(b)?(a):(b))
#define LJ_QMAX 16
#define LJ_RUN_MAX 4
#define FILE_LIMIT 900000
#define get_ms_clock() (test_clock/1000)
#define get_us_clock() test_clock
#define cli() 0
#define sei(x) ((void)(x))
#define rp_now() 0u
#define rp_elapsed(tag,x) ((void)(x))
#define lj_hb_mark() ((void)0)
#define lj_wlog(t,w,b,a) ((void)(t))
#define set_type(h,s) memcpy((h)->type,s,4)
#define cover_torn_block(...) assert(0)

typedef struct __attribute__((packed,aligned(4))) {
    char type[4]; unsigned blockSize; uint64_t timestamp; unsigned frameNumber,pad;
} mlv_audf_hdr_t;
struct output { unsigned written,chunk,audio_frames,ok,file; };
static struct { unsigned tick; } lj_q[LJ_QMAX];
static struct { unsigned period,last,frames; } clip;
static unsigned lj_qhead,lj_qtail,mlv_stop_flags,write_bytes,audio_block_bytes;
static unsigned out_audio_ch=2, out_audio_ch_dead, sound_channels,sound_display=1;
static struct pcm_monitor sound_meter,sound_right;
static uint32_t lj_aud_param[9];
static unsigned lj_aud_base=64,lj_aud_settle_ms,lj_aud_frames;
static unsigned lj_aud_skip_left,lj_aud_started_write,lj_aud_err,lj_aud_bytes_out;
static unsigned lj_aud_wpos,lj_aud_rpos,lj_aud_drop,lj_aud_gap,lj_aud_stop_seen,lj_aud_on,lj_aud_cbs;
static uint64_t lj_aud_t0,lj_aud_bytes_in,test_clock;
static int lj_aud_t0_valid,lj_aud_offset_us;
static uint8_t lj_aud_zero[24+96000],ring[0x180000+128] __attribute__((aligned(32)));
static int16_t dma[48002];
static unsigned event[57], busy, owner, fail, inputs, stops, ends, waits, pushed, blocks;
#define LJ_W(a) ((a)==0xa59c ? owner : (a)<0x1000 ? event[((a)-4)/4] : 1u)
#define clip_time_us(t,s) ((uint32_t)((t)-(s)))
static void close_chunk(struct output *out){assert(out->written);}
static int open_chunk(struct output *out){out->written=out->audio_frames=0; return 1;}
static void msleep(unsigned ms);
static int16_t left(unsigned i){return i%8192;}
static int16_t right(unsigned i){return -(int)(12000+i%16384);}
static int FIO_WriteFile(unsigned file,const mlv_audf_hdr_t *h,unsigned bytes)
{
    assert(!memcmp(h->type,"AUDF",4) && h->blockSize==bytes && !h->pad && !(bytes%4));
    assert(h->frameNumber==blocks++ && h->timestamp==(uint64_t)pushed*1000000/48000);
    const int16_t *p=(const int16_t *)(h+1);
    for(unsigned i=0;i<(bytes-24)/4;i++,pushed++)
    {
        assert(p[2*i]==left(pushed));
        assert(p[2*i+1]==right(pushed));
    }
    return bytes;
}
#include "audio_parts.h"

static int active(unsigned mask,unsigned lock){assert(!lock);return mask ? (busy & mask)!=0 : busy!=0;}
static int init(unsigned a,unsigned b,unsigned c,unsigned d){
    assert(!(owner&~16u) && a==1 && !b && c==1 && d==1);owner|=1;return 0;
}
static int params(uint32_t *p){
    assert(owner && p[0]==48000 && p[1]==16 && p[2]==2 && p[3]==1 && !p[4] && !p[5] && p[6]==1);
    assert(p[7]==(uint32_t)(uintptr_t)stereo_start_cb && p[8]==(uint32_t)(uintptr_t)stereo_data_cb);
    assert(p[9]==(uint32_t)(uintptr_t)stereo_stop_cb && p[10]==stereo_id && p[11] && !p[12]);
    return fail==1;
}
static int start(unsigned mode){
    assert(mode==2);
    if(fail!=4) stereo_start_cb(stereo_id,fail==2);
    return 0;
}
static int input(void){inputs++;return 0;}
static int stop(unsigned mode){assert(mode==3);stops++;return 0;}
static int end(unsigned mode){assert(mode==4);ends++;owner&=~1u;return 0;}
static void msleep(unsigned ms){
    assert(ms==10 && stereo_phase==ST_STOP);
    waits++;
    if(fail!=3) stereo_stop_cb(stereo_id,0);
}
static void finish(void){lj_aud_stop();stereo_finish();}
int main(void)
{
    stereo_rom=(struct stereo_device){active,init,params,start,input,stop,end};
    canon_busy=1;assert(!lj_aud_start() && !owner);canon_busy=0;
    busy=1; assert(!lj_aud_start() && !owner); busy=0;
    lj_aud_on=1; assert(!lj_aud_start() && !owner); lj_aud_on=0;
    fail=1; assert(!lj_aud_start());finish();assert(ends==1 && !stops && !owner);
    fail=2; assert(lj_aud_start() && stereo_fault && !inputs);finish();
    assert(stops==1 && ends==2 && (lj_aud_err&0x200));
    owner=16;busy=32;assert(!stereo_ready());
    busy=1;assert(!stereo_ready());
    busy=16;assert(!stereo_ready());
    busy=2;owner=17;assert(!stereo_ready());
    owner=0x1010;assert(!stereo_ready());
    owner=16;assert(stereo_ready());
    fail=4; assert(lj_aud_start() && stereo_phase==ST_WAIT);finish();
    stereo_start_cb(stereo_id,0);assert(!inputs && owner==16 && stereo_ready());
    owner=busy=0;
    unsigned prev=stereo_id;
    fail=0;assert(lj_aud_start() && inputs==1 && sound_channels==2);
    assert(!stereo_has_pcm());
    stereo_stop_cb(prev,0);stereo_error_cb(prev,5);stereo_data_cb(prev,0);
    assert(!stereo_fault && !stereo_stopped);
    struct output out={.ok=1};
    uint64_t sum=0,base=UINT32_MAX-650000ull;
    clip.period=40000;
    for(unsigned cb=0;cb<40;cb++)
    {
        for(unsigned i=0;i<24000;i++)
        {
            dma[2*i+2]=left(cb*24000+i);
            dma[2*i+3]=right(cb*24000+i);
        }
        /* First span ends halfway through a pair. */
        event[53]=4;event[54]=47802;event[55]=47806;event[56]=48198;
        test_clock=base+500000ull*(cb+1);
        stereo_data_cb(stereo_id,4);
        assert(stereo_has_pcm());
        assert(lj_aud_wpos==96000*(cb+1) && lj_aud_t0==base && !lj_aud_drop);
        clip.frames=((cb+1)*25+1)/2;clip.last=base+(clip.frames-1)*clip.period;
        for (unsigned pass=0;pass<3;pass++)
            assert(lj_aud_write(&out,base,lj_aud_limit(base),0,&sum));
    }
    lj_aud_finish(base,lj_aud_limit(base));stereo_finish();
    assert(lj_aud_write(&out,base,lj_aud_limit(base),1,&sum));
    assert(!lj_aud_err && pushed==20*48000 && out.chunk>=3 && !owner);
    assert(sound_meter.peak==8191 && sound_right.peak==28383);
    assert(sound_meter.samples==pushed && sound_meter.samples==sound_right.samples && !sound_meter.skipped);
    stereo_data_cb(stereo_id,4);assert(lj_aud_wpos==3840000);
    assert(lj_aud_start() && !lj_aud_wpos && inputs==2);
    event[56]-=2;stereo_data_cb(stereo_id,4);
    assert(!stereo_has_pcm() && !lj_aud_wpos && lj_aud_drop==1);
    stereo_error_cb(stereo_id,9);finish();assert(lj_aud_err&0x200);
    assert(lj_aud_start());waits=0;fail=3;finish();
    assert(waits==100 && stereo_phase==ST_LOCKED && owner && !stereo_ready());
    puts("Stereo: 960000 L/R pairs, DMA and ring wraps, split AUDF, clock wrap, stale callbacks, faults and stop timeout passed");
    return 0;
}
