"""Exercise the recorder's real preview poller and launch gate after capture exits."""
from pathlib import Path
import re

def fixture(src):
    defines = '\n'.join(re.findall(r'^#define LJ_(?:KG_BEFORE|EMPTY) .*$', src, re.M))
    poll = src[src.index('static void lj_e_poll(void)'):src.index('static uint32_t lj_start_ph')]
    gate = src[src.index('static int lj_wait_ready_phase'):src.index('static uint32_t lj_encode(')]
    gate = gate.replace('uint32_t shb =', 'uintptr_t shb =')
    if 'lj_launch_current(' in gate:
        defines+='\nstatic int lj_drain_window;\nstatic uint32_t lj_drain_floor;\n#define CHECK_LAUNCH 1\n'
    return '#include <stdint.h>\n'+defines+"""
static volatile uint32_t lj_e_last, lj_e_val, lj_job_e1, lj_job_ts;
static uint32_t clock_us, lj_kick_t, lj_kwait, lj_late_start, lj_start_ph;
static uint32_t lj_phase_miss, lj_deferred, lj_last_rise, lj_sleeps, gate;
static volatile int lj_cap_alive;
static unsigned frozen, pause_at, origin;
#define lj_shadow_base() ((uintptr_t)&gate-0x82408u)
#define msleep(t) (clock_us+=(t)*1000u)
static uint32_t get_us_clock(void) {
    if (pause_at && clock_us-origin >= pause_at) {
        clock_us+=15000; pause_at=0;
    }
    return clock_us+=25;
}
static uint32_t shadow(uint32_t addr) {
    (void)addr;
    return frozen ? 2 : 2+((clock_us-origin)/40000)%3;
}
#define LJ_W(addr) shadow(addr)
"""+poll+gate+"""
/* Start polling with an already changed preview address. The first
 * observation tells us nothing about the actual time of that change. */
static int run_case(uint32_t start, unsigned lag, unsigned pause, int high)
{
    origin=start;
    clock_us=start+lag;
    pause_at=pause;
    lj_e_last=start-40000;
    lj_e_val=1;
    lj_kick_t=start-20000;
    lj_cap_alive=0;
    gate=high ? 1u<<28 : 0;
    uint32_t ready=32,elapsed=0;
    int ok=lj_wait_ready_phase(&ready,clock_us,&elapsed);
    if(frozen) return ok || !lj_phase_miss ? 3 : 0;
    if(!ok || !elapsed || clock_us-origin>160000) return 2;
#ifdef CHECK_LAUNCH
    if(lj_start_ph < 2000 || lj_start_ph > 10000 || lj_last_rise != clock_us) return 5;
    if(!lj_launch_current(clock_us) || lj_launch_current(clock_us+10001)) return 4;
#endif
    uint32_t actual=(clock_us-origin)%40000;
    if(clock_us-origin<40000 || actual<2000 || actual>10000) return 1;
    return 0;
}
static int check(void) {
    int rc=run_case(100000,17000,0,0);
    if(rc) return rc;
    for(unsigned lag=0;lag<40000;lag+=500)
        for(int high=0;high<=1;high++)
            for(unsigned i=0;i<3;i++) {
                rc=run_case(UINT32_MAX-27000,lag,i==1?39900:i==2?41000:0,high);
                if(rc) return rc;
            }
    if(lj_kwait || lj_deferred || !lj_late_start || !lj_sleeps) return 6;
    frozen=1;
    for(int high=0;high<=1;high++) {
        rc=run_case(200000,17500,0,high);
        if(rc) return rc;
    }
    return 0;
}
#ifdef __arm__
void _start(void) {
    int rc=check();
    __asm__ volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");
}
#else
int main(void) { return check(); }
#endif
"""

if __name__=='__main__':
    import sys
    path=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parents[2]/'modules/raw_video/mlv_lite/fhd_lj.h'
    print(fixture(path.read_text()))
