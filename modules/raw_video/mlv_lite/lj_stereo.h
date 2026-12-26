/* 5D4 1.3.3 only. SoundDev movie capture, following Canon's FE2547F2
 * factory test. AudioMusic (FE27419C) supports one channel only.
 * All calls except input_start run on the recorder task. No changes to
 * Canon's wind filter, attenuator, gain, or persistent settings. */
struct stereo_device {
    int (*active)(unsigned, unsigned);
    int (*init)(unsigned, unsigned, unsigned, unsigned);
    int (*params)(uint32_t *);
    int (*start)(unsigned);
    int (*input_start)(void);
    int (*stop)(unsigned);
    int (*end)(unsigned);
};
#ifndef LJ_STEREO_TEST
static const struct stereo_device stereo_rom = {
    (void *)0xfe277963, (void *)0xfe449a13, (void *)0xfe44a01b,
    (void *)0xfe449aa9, (void *)0xfe449b4b, (void *)0xfe449adf,
    (void *)0xfe449b11
};
#else
static struct stereo_device stereo_rom;
#endif

enum stereo_phase { ST_IDLE, ST_INIT, ST_WAIT, ST_STARTING, ST_RUN, ST_STOP, ST_LOCKED };
static volatile enum stereo_phase stereo_phase;
static volatile uint32_t stereo_id, stereo_fault, stereo_stopped;
static uint32_t stereo_param[13];

static void stereo_start_cb(uint32_t id, uint32_t status)
{
    uint32_t irq=cli();
    if (id!=stereo_id || stereo_phase!=ST_WAIT || stereo_fault) { sei(irq); return; }
    stereo_phase=ST_STARTING;
    sei(irq);
    int bad=status || stereo_rom.input_start();
    irq=cli();
    if (bad) stereo_fault=1;
    if (stereo_phase==ST_STARTING) stereo_phase=ST_RUN;
    sei(irq);
}

static void stereo_data_cb(uint32_t id, uint32_t obj)
{
    /* Check the generation and admit the copy in one critical section.
     * A delayed callback must never reach a new ring (including mono). */
    uint32_t irq=cli();
    if (id!=stereo_id || stereo_phase!=ST_RUN || !lj_aud_take || stereo_fault)
    { sei(irq); return; }
    if (!obj || lj_aud_inflight) { stereo_fault=2; sei(irq); return; }
    lj_aud_inflight++;
    sei(irq);
    lj_aud_receive(obj);
    irq=cli();
    lj_aud_inflight--;
    sei(irq);
}

static void stereo_stop_cb(uint32_t id, uint32_t obj)
{
    uint32_t irq=cli();
    if (id==stereo_id && stereo_phase>=ST_WAIT && stereo_phase<=ST_STOP)
    {
        if (stereo_phase!=ST_STOP) stereo_fault=3;
        stereo_stopped=1;
        lj_aud_stop_seen++;
    }
    sei(irq);
}

static void stereo_error_cb(uint32_t id, uint32_t error)
{
    uint32_t irq=cli();
    if (id==stereo_id && stereo_phase!=ST_IDLE) stereo_fault=4;
    sei(irq);
}

/* SoundDev owns bit 0 for movie capture. Canon can leave its separate
 * bit 4 set throughout Movie Live View (FE449D16). Init and end share
 * the device in this state. Never clear another client's flag. */
static uint32_t stereo_prior;
static int stereo_standby(uint32_t flags)
{
    if (!flags) return !stereo_rom.active(0,0);
    return flags==0x10 && stereo_rom.active(2,0)==1;
}

static int stereo_ready(void)
{
    return !lj_aud_on && stereo_phase==ST_IDLE && LJ_W(0xa5d0) &&
           LJ_W(0xa594) && LJ_W(0x11124) && stereo_standby(LJ_W(0xa59c));
}

/* The wrapper can return success without starting the ADC. The caller
 * also requires a successful callback and complete PCM before video. */
static int stereo_begin(void)
{
    if (RECORDING_H264 || !stereo_ready()) return 0;
    stereo_prior=LJ_W(0xa59c);
    stereo_id++;
    if (!stereo_id) stereo_id++;
    stereo_fault=stereo_stopped=0;
    stereo_phase=ST_INIT;
    if (stereo_rom.init(1,0,1,1)) { stereo_phase=ST_LOCKED; return 0; }
    uint32_t param[13]={48000,16,2,1,0,0,1,
        (uintptr_t)stereo_start_cb, (uintptr_t)stereo_data_cb,
        (uintptr_t)stereo_stop_cb, stereo_id, (uintptr_t)stereo_error_cb, 0};
    memcpy(stereo_param,param,sizeof(param));
    if (stereo_rom.params(stereo_param) || stereo_fault || RECORDING_H264) return 0;
    lj_aud_take=1;
    stereo_phase=ST_WAIT;
    if (stereo_rom.start(2)) { stereo_fault=5; return 0; }
    return 1;
}

static int stereo_has_pcm(void)
{
    return stereo_phase==ST_RUN && !stereo_fault && !lj_aud_drop &&
           lj_aud_t0_valid && lj_aud_wpos;
}

/* After lj_aud_stop closes admission and drains any copy. Don't issue
 * DeviceOff while Canon could still be starting or producing buffers. */
static void stereo_finish(void)
{
    if (stereo_phase==ST_IDLE) return;
    if (stereo_phase==ST_LOCKED) goto locked;
    if (stereo_phase!=ST_INIT)
    {
        for (unsigned i=0; i<100 && stereo_phase==ST_STARTING; i++) msleep(10);
        uint32_t irq=cli();
        int busy=stereo_phase==ST_STARTING;
        stereo_phase=busy ? ST_LOCKED : ST_STOP;
        sei(irq);
        if (busy || (!stereo_stopped && stereo_rom.stop(3))) goto locked;
        for (unsigned i=0; i<100 && !stereo_stopped; i++) msleep(10);
        if (!stereo_stopped) goto locked;
    }
    if (stereo_rom.end(4) || LJ_W(0xa59c)!=stereo_prior) goto locked;
    for (unsigned i=0; i<20 && !stereo_standby(stereo_prior); i++) msleep(10);
    if (LJ_W(0xa59c)!=stereo_prior || !stereo_standby(stereo_prior)) goto locked;
    if (stereo_fault) lj_aud_err|=0x200;
    stereo_phase=ST_IDLE;
    return;
locked:
    stereo_phase=ST_LOCKED;
    lj_aud_err|=0x200;
}
