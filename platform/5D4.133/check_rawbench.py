"""Portable, synthetic build checks. Timings are informational on a shared host."""
from pathlib import Path
from contextlib import nullcontext
from unittest.mock import patch
from types import SimpleNamespace
import zlib
import json
import shutil
import os
import struct
import subprocess
import sys
import tempfile
import time

root=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(root/'tools'))
import rawbench as rb

tests=root/'modules/raw_video/mlv_lite/tests'


def check(tmp):
    import check_trace
    check_trace.check(tmp)
    def build(path):
        exe=tmp/path.stem
        cmd=[os.environ.get('CC','cc'),'-std=gnu11','-O2','-Wall','-Wextra','-Werror','-I',str(tmp)]
        if path.stem=='lj_store':
            from rawbench_trace import QUEUE
            cmd.append(f'-DLJ_QMAX={QUEUE}')
        if path.stem=='lj_cost':
            cmd+=['-Wno-unused-function']
        if os.environ.get('SANITIZE'):
            cmd+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
        subprocess.run(cmd+[path,'-o',exe],check=True)
        return exe

    def run(exe):
        return subprocess.check_output([exe],text=True,timeout=20)

    for name in ('lj_huffman','lj_geometry','lj_verify','lj_shoot','lj_async'):
        run(build(tests/(name+'.c')))
    store=build(tests/'lj_store.c')
    elapsed=[]
    for _ in range(5):
        start=time.perf_counter_ns()
        result=run(store)
        elapsed.append((time.perf_counter_ns()-start)//1000)
        assert 'wraps' in result
    mod=root/'modules/rawbench'
    run(build(mod/'test_cpu.c'))
    if shutil.which('qemu-arm') and shutil.which('arm-none-eabi-gcc'):
        import check_lj_drain
        gate=tmp/'drain.c'
        gate.write_text(check_lj_drain.fixture((tests.parent/'fhd_lj.h').read_text()))
        for source in (mod/'test_arm.c',gate):
            subprocess.run(['arm-none-eabi-gcc','-O2','-marm','-march=armv5te','-ffreestanding',
                            '-nostdlib','-Wl,-e,_start',source,'-lgcc','-o',tmp/'arm'],check=True)
            subprocess.run(['qemu-arm',tmp/'arm'],timeout=10,check=True)
    profile_exe=build(tests/'lj_profile.c')
    trace=run(profile_exe)
    p=rb.analyze(trace)['profiles'][0]
    assert p['trace_calibration_us_per_frame']>0
    assert p['encoder_failures']==dict(unpublished=None,attempts=[],truncated=0)
    # Two failures on frame 0, then a successful retry. Frame 1 never published.
    test_log='''RP1 2 1 0 0 0 0 0 0 0 0 0 0
RPENV 2 0 0 0 0 4 3 0
RPC 0 1000 5 2 1
RPC 1 41000 5 2 1
RPE 0 1100 0 180000 20000 100 19000 5 1500000 0 3
RPFAILS 3
RPFAIL 0 1 1100 80000 4 0 2000 12000 50000 0 0
RPFAIL 0 2 81100 60000 7 1 2000 92000 50000 1 0
RPFAIL 1 1 181200 80000 5 1 4294967295 192000 50000 1 2
RPEND'''
    def failures(log):
        return rb.analyze(log)['profiles'][0]['encoder_failures']
    dumped=failures(subprocess.check_output([profile_exe,'failures'],text=True,timeout=10))
    assert dumped['truncated']==1 and dumped['unpublished']==list(range(33))
    assert len(dumped['attempts'])==32 and dumped['attempts'][-1]==dict(
        frame=31,attempt=1,at_us=2490100,duration_us=60000,reason='engine_error',
        draining=True,phase_us=None,kick_age_us=12000,wait_us=50000,
        completion_wakes=1,engine_error=42,recovered=False)
    data=failures(test_log)
    assert data['unpublished']==[1] and data['attempts'][1]['reason']=='missing_eoi'
    assert [r['recovered'] for r in data['attempts']]==[True,True,False]
    assert data['attempts'][2]['phase_us'] is None
    assert failures(test_log.split('RPFAILS')[0]+'RPEND')['attempts'] is None
    for bad in ('RPFAILS 2','RPFAILS 4','RPFAILS 3\nRPFAILS 3'):
        try:
            failures(test_log.replace('RPFAILS 3',bad))
        except ValueError:
            continue
        raise AssertionError('accepted inconsistent failed attempt count')
    for old,new in [('RPFAIL 0 2','RPFAIL 0 1'),('60000 7','60000 99'),('RPFAIL 1 1','RPFAIL 2 1')]:
        try:
            failures(test_log.replace(old,new))
        except ValueError:
            continue
        raise AssertionError('invalid attempt accepted')
    assert p['writer_stalls']==dict(calls=[],sampling=True,errors=0,truncated=False)
    crossing=dict(at=2**32-10000,duration=400000,frame=2,bytes=3200000,depth=11,frames=2,ok=1)
    def observe(header,samples):
        return rb.writer_stalls([crossing],[dict(at=1000)],[dict(at=12000,total=32000)],header,samples)
    sample=[0,250000,1,2,53]
    event=observe([2,0,0],[sample,[0,350000,2,0,0]])['calls'][0]
    assert event['capture_starts']==event['encode_completions']==1
    assert event['samples'][0]['waiting'] and not event['samples'][1]['waiting']
    assert not observe(None,[])['sampling']
    for header,samples in ((None,[sample]),([1,0,0],[]),([1,0,1],[sample]),
                           ([2,0,0],[sample,sample]),([1,0,0],[[1,250000,1,0,0]]),
                           ([1,0,0],[[0,400001,1,0,0]]),([1,0,0],[[0,350000,0,1,1]])):
        try:
            observe(header,samples)
        except ValueError:
            continue
        raise AssertionError('accepted invalid writer wait sample')
    rows=[dict(frame=i,at=(2**32-1000+t)%2**32) for i,t in enumerate([0,40000,100000,220000])]
    assert rb.capture_slots(rows,40000)['missing_periods']==3
    jobs=[dict(at=t,frames=1,duration=n,bytes=1000) for t,n in [(0,60000),(70000,50000),(120000,1)]]
    lag=rb.write_window(jobs,40000)
    assert lag['peak_schedule_lag_us']==40000 and lag['end_schedule_lag_us']==1
    exp=['LJEXPOSURE count=3 dropped=0 frame,tick_us,raw_iso,auto_iso,tv,av',
         'LJEXP -1 ffffffff 0 0 0 0','LJEXP 0 200 0 80 56 24','LJEXP -2 302 0 80 56 24']
    session=rb.analyze('test.MLV FHD-LJ92 25p\n'+'\n'.join(exp))['sessions'][0]
    assert session['exposure']['samples'][1]['raw_auto_iso']==80
    try:
        rb.exposure_trace(exp[:-1])
    except ValueError:
        pass
    else:
        raise AssertionError('accepted a truncated exposure trace')
    assert p['trend'][-1]['saved']==250 and len(p['trend'])==3
    assert p['cpu']['coverage_ok'] and p['cpu']['tasks']['writer']['percent']==40
    metric=p['stage_us']['cache_clean']
    assert metric['sum']==2**32+2 and metric['p50_upper']==3 and metric['maximum']==2**32-1
    assert p['observed_fps']['capture']==p['observed_fps']['encode']==25
    assert rb.simulate([40000]*4,25,1,40000,40,extra={2:40})['dropped']==2
    # The pause hits a transfer already in progress. Its buffer stays pinned.
    blocked=rb.simulate([80000,40000,40000],25,1,120000,100,1)
    assert blocked['dropped']==1 and blocked['drain_us']==100000
    assert blocked['queue_us']['maximum']==140000
    assert rb.simulate([80000,40000,40000],25,1,120000,0)['dropped']==0
    late=rb.simulate([80000,40000,40000],25,1,120000,50,1,{2:50})
    assert late==blocked
    failed_first=rb.analyze(trace.replace('RPC 0 1000 9000 10 1','RPC 0 1000 9000 10 0'))
    assert failed_first['profiles'][0]['start_us']['first_capture']==41000
    header='x FHD-LJ92 captured=384 encoded=384 failed=0 overruns=0 cap_stalls=0 saved=384 write_fail=0\n'
    meta='RPMETA 42 1 1920 1080 0 0 SD 1 0 0 0 6 4\n'
    clean=header+meta+trace.replace('RP1 385 385 385','RP1 384 384 384').replace('2004096 1 1 0','2004096 1 1 1')
    baseline=rb.analyze(clean)
    assert 'allocation' not in baseline['sessions'][0]
    takes=rb.analyze(header+'  shoot_before=200000000 shoot_request=67108864 shoot_usable=0 shoot_us=44\n'
                    +'  shoot_result=late shoot_submit_us=40 shoot_grant_us=0 srm_us=550\n'
                    +header+'  shoot_before=42 shoot_request=0\n')['sessions']
    assert takes[0]['allocation']==dict(shoot_before=200000000, shoot_request=67108864,
        shoot_usable=0, shoot_us=44, shoot_result='late', shoot_submit_us=40, shoot_grant_us=0, srm_us=550)
    assert takes[1]['allocation']==dict(shoot_before=42, shoot_request=0)
    startup=rb.analyze(header+'  standby=1 edges=2 edge_age_ms=11 warm_tries=1 ring_first=1 scratch_count=0\n'
                       +'  prime_us=20123 reused=1 selector_ready=1 cold_attempts=0 ring_us=38000\n'
                       +'  prewrite=0 setup_ms=60 first_queue_ms=99 writer_sem=1\n'
                       +header+'  prewrite=0 setup_ms=490\n')['sessions']
    assert startup[0]['startup']==dict(standby=1,edges=2,edge_age_ms=11,warm_tries=1,ring_first=1,
        scratch_count=0,prime_us=20123,reused=1,selector_ready=1,cold_attempts=0,ring_us=38000,
        prewrite=0,setup_ms=60,first_queue_ms=99,writer_sem=1)
    assert startup[1]['startup']==dict(prewrite=0,setup_ms=490)
    window=baseline['profiles'][0]['write_window']
    assert window['calls']==384 and window['inter_write_us']['maximum']==20000
    assert window['active_us']+window['inter_write_us']['sum']==window['wall_us']
    # Two frames in 60ms beat the 25p budget, one in 50ms misses it.
    writes=[dict(at=2**32-30000,duration=60000,frames=2,bytes=6000000),
            dict(at=40000,duration=50000,frames=1,bytes=3000000)]
    window=rb.write_window(writes,40000)
    assert window['wall_us']==120000 and window['nominal_surplus_frames']==0
    assert window['service_per_frame_us']['over_budget']==1
    assert window['elapsed_MBps']==window['required_MBps']==75
    assert window['inter_write_us']['sum']==10000
    for malformed in (dict(at=29999),dict(frames=0),dict(bytes=0)):
        try:
            rb.write_window([writes[0],dict(writes[1],**malformed)],40000)
        except ValueError:
            continue
        raise AssertionError('invalid video write accepted')
    audio = '  audio on=1 bytes_out=96000 AUDF=1 drops=0 offset_us=-37000 err=0'
    sound = clean.replace(meta, audio+'\n'+meta.replace('SD 1 0 0','SD 1 0 1'))
    assert not any(rb.health(rb.analyze(sound)).values())
    for old,new,field in [('err=0','err=4a','audio_error'),('drops=0','drops=1','audio_drops'),
                          ('AUDF=1','AUDF=0','audio_missing')]:
        assert rb.health(rb.analyze(sound.replace(old,new)))[field]
    gap = clean.replace('RPC 0 1000 ', 'RPC 0 0 ').replace('RPC 1 41000 ', 'RPC 1 60000 ')
    assert rb.health(rb.analyze(gap))['missing_capture_periods']==1
    def policy(pressure,auto,fmt):
        opts=f'RPPOLICY {pressure} {auto}\nRPOPT 12 0 0 0\n'
        return rb.analyze(clean.replace(meta,opts+meta.replace('42 1 ',f'42 {fmt} ')))
    default=policy(0,0,1)
    assert not rb.compare(default,policy(1,0,1),10,'pressure')['failures']
    assert not rb.compare(default,policy(0,1,1),10,'table_advice')['failures']
    for other in (policy(0,1,5),policy(0,1,2),policy(1,1,1)):
        try:
            rb.compare(default,other,10,'table_advice')
        except ValueError:
            continue
        raise AssertionError('accepted confounded selector comparison')
    stable=rb.compare(baseline,baseline,10)
    assert not stable['increases'] and not stable['failures']
    slower=rb.analyze(clean.replace(' 20000 2004096',' 30000 2004096'))
    assert 'RPW.duration.p99' in rb.compare(baseline,slower,10)['increases']
    # One very slow last write avoids overlap and is invisible at p99.
    last=clean.rindex(' 20000 2004096')
    final_write=clean[:last]+clean[last:].replace(' 20000 2004096',' 2000000 2004096',1)
    stall=rb.analyze(final_write)
    observed=rb.analyze(final_write.replace('RPWAIT 0 0 0','RPWAIT 1 0 0\nRPWS 383 270000 1 2 53'))
    late_call=observed['profiles'][0]['writer_stalls']['calls'][0]
    assert late_call['index']==383 and late_call['samples'][0]['wait_value']==53
    regressions=rb.compare(baseline,stall,10)['increases']
    assert 'RPW.duration.maximum' in regressions and 'RPW.duration.p99' not in regressions
    for key in ('overruns','failed','write_fail','cap_stalls'):
        bad=rb.analyze(clean.replace(key+'=0',key+'=1'))
        assert key in rb.compare(baseline,bad,100)['failures']
    for old,new,key in [('saved=384','saved=383','unsaved'),
                        ('2004096 1 1 1','2004096 1 1 0','write_failures'),
                        ('9000 10 1','9000 10 0','capture_failures')]:
        assert key in rb.compare(baseline,rb.analyze(clean.replace(old,new,1)),10)['failures']
    for other in (clean.replace('SD','CF'),clean.replace('1920','1280'),
                  clean.replace('SD 1','SD 0'),clean.replace(meta,''),clean+header):
        try:
            rb.compare(baseline,rb.analyze(other),10)
        except ValueError:
            continue
        raise AssertionError('unmatched report accepted')
    ram=clean.replace('RPENV 0 ','RPENV 1 ').replace('saved=384','saved=0').replace('encoded=384','encoded=0')
    ram=ram.replace('RP1 384 384 384','RP1 384 0 0')
    ram='\n'.join(line for line in ram.splitlines() if not line.startswith(('RPE ','RPW ')))
    cap=rb.analyze(ram)
    assert not any(rb.health(cap).values())
    assert cap['profiles'][0]['observed_fps']['encode'] is None
    assert rb.compare(baseline,cap,10,'mode')['factor']=='mode'
    options='RPOPT 6 0 1 0\nRPMOD rawbench\nRPMOD mlv_lite\n'
    varied=rb.analyze(clean.replace(meta,options+meta))
    assert varied['profiles'][0]['settings']['batch']==6
    pressure=rb.analyze(clean.replace(meta,'RPPOLICY 1 0\n'+options+meta))
    assert rb.compare(varied,pressure,0,'pressure')['factor']=='pressure'
    assert varied['profiles'][0]['settings']['modules']==['mlv_lite','rawbench']
    log=clean.replace('RPMETA 42','RPMETA 5').encode()
    calls=[]
    status=dict(live_view=1,movie_mode=1,raw_enabled=1,recorder=1,format=1,busy=0,pending=0,menu=0)
    def request(op,page,download):
        assert download and page==0x52415718
        calls.append('read')
        return 0x2001,struct.pack('<II',len(log),zlib.crc32(log)),log
    def remote(req,cmd):
        nonlocal log
        if cmd=='test-take':
            calls.append('take')
            log+=clean.encode()
        return status
    ticks=iter([0xfffffffe,45,46,40,45,46,100,105,106])
    ctrl=SimpleNamespace(session=lambda:nullcontext(request),remote=remote,
                         run=lambda req:dict(uptime_ms=next(ticks)),
                         bridge=SimpleNamespace(RAWUSB_OPCODE=1))
    with patch.dict(sys.modules,{'5d4_control':ctrl}), patch.object(rb.time,'sleep'):
        rb.campaign(tmp/'runs',2)
        assert calls==['take','read','take','read']
        assert json.loads((tmp/'runs/take-1.json').read_text())['standby']['after']['uptime_ms']==46
        assert (tmp/'runs/take-1.log').read_bytes()==(tmp/'runs/take-2.log').read_bytes()==clean.encode()
        ctrl.remote=lambda req,cmd:status
        try:
            rb.campaign(tmp/'stale',1)
        except RuntimeError as exc:
            assert 'stale' in str(exc)
        else:
            raise AssertionError('stale log accepted')
    assert p['start_us']['first_saved']==60000 and p['write_failures']==1
    assert p['latency_us']['encoder_queue']['p99']==90
    assert p['latency_us']['capture_interval']['over_budget']==0
    assert p['dropped_samples']==dict(RPC=1,RPE=1,RPW=1)
    for invalid in (trace.replace('RPB 0 1','RPB 0 2'),trace[:-10],trace.replace('RPC 0 ','',1),trace.replace('RP1 385','RP1 1')):
        try:
            rb.analyze(invalid)
        except ValueError:
            continue
        raise AssertionError('bad trace accepted')
    mod=root/'modules/rawbench'
    src=(mod/'rawbench.c').read_text()
    (tmp/'sweep.inc').write_text(src[src.index('#define MIB'):src.index('static void write_test')])
    cases=rb.analyze(run(build(mod/'test_sweep.c')))['sweeps']
    assert [s['result'] for s in cases]==['Transfer failed','Cancelled','OK','OK','OK']
    assert cases[0]['failed']==1 and cases[2]['groups']['4096+512']['us']['n']==2
    assert set(cases[4]['groups'])=={'4096+0','4096+512'}
    assert all(v['us']['n']==100 for v in cases[4]['groups'].values())
    costs={}
    for line in run(build(tests/'lj_cost.c')).splitlines():
        pattern,bits,canon,alt=line.split()
        assert int(alt)>0 and (bits=='10' or int(canon)>0)
        costs[pattern+'_'+bits]=[int(canon) or None,int(alt)]
    assert len(costs)==24
    assert rb.stats(range(1,101),90)['p99']==99
    assert rb.stats(range(1,101),90)['over_budget']==10
    assert rb.simulate([40000]*4,25,1,40000,0)['dropped']==0
    assert rb.simulate([40000]*4,25,1,40000,40)['dropped']==1
    assert rb.simulate([40001],25,1,40000,0)['dropped']==1
    assert rb.simulate([50000,10000,10000],25,1,50000,0)['dropped']==1
    report=rb.replay([3000000]*300,25,80,32)
    assert report['scenarios'][0]['dropped']==0 and report['scenarios'][-1]['dropped']>0
    # Model inward rounding for unaligned grant bases. A silent take
    # should reclaim only the audio ring, without changing other leases.
    areas=rb.recorder_segments(4)
    with_pcm=rb.recorder_segments(4,reserve_audio=True)
    assert areas[0]-with_pcm[0]==768*1024 and areas[1:]==with_pcm[1:]
    assert areas[0]==areas[1]-7*0x4cf000-0x12000
    assert rb.recorder_segments(4,legacy=True)[0]==areas[1]-(7*5<<20)-0x12000
    assert rb.recorder_segments(3,unaligned=True)==[n-4096 for n in areas[:3]]
    for invalid in (0,5):
        try:
            rb.recorder_segments(invalid)
        except ValueError:
            continue
        raise AssertionError('invalid SRM count')
    # More than 128 small JPEGs can fit the existing four grants.
    # Larger ones still run out of space, despite spare queue entries.
    for size in (1<<20, 1800000):
        hold=rb.pipeline([size]*165,25,100,None,[20000],0,{0:5600},
                         segment_bytes=rb.recorder_segments(4,unaligned=True))
        for row in hold['scenarios']:
            if size==1<<20:
                assert row['peak_queue']>=140 and not row['dropped']
            else:
                assert row['peak_queue']<128 and row['dropped']>0
    # A fragmented shooting suite supplies real space beyond the four
    # first-job leases, even with the worst inward alignment per chunk.
    segments=rb.recorder_segments(4,unaligned=True)+[(32<<20)-4096]*2
    expanded=rb.pipeline([1800000]*150,25,100,None,[20000],0,{0:4200},segment_bytes=segments)
    assert all(not row['dropped'] for row in expanded['scenarios'])
    baseline=rb.pipeline([1800000]*150,25,100,None,[20000],0,{0:4200},segment_bytes=segments[:4])
    assert all(row['dropped'] for row in baseline['scenarios'])
    # Larger leases require more than 256 records to absorb a long pause.
    deep=rb.recorder_segments(4,unaligned=True)+[(32<<20)-4096]*14
    burst=rb.pipeline([1<<20]*340,25,100,None,[20000],0,{0:12000},segment_bytes=deep)
    assert all(row['peak_queue']>290 and not row['dropped'] for row in burst['scenarios'])
    # Test both sides of an exact fifth reservation boundary.
    boundary=4*((3000000+4095)//4096)*4096+4096+(5<<20)
    for delta in (0,-4):
        case=rb.pipeline([3000000]*20,25,100,None,[10000],0,{0:1000},
                         segment_bytes=[boundary+delta])
        for row in case['scenarios']:
            assert row['peak_queue']==(5 if not delta else 4)
            assert row['first_drop']==row['peak_queue']+6
    # Exact deadline ties retire before capture. Slow encoding alone
    # saturates the input ring without blocking on the output pool.
    steady=rb.pipeline([1000]*300,25,80,[8],[40000,50000],0,{})
    for row in steady['scenarios']:
        assert row['saved']+row['dropped']==300 and not row['blocked_us']
        assert row['dropped']==(0 if row['encoder_us']==40000 else 55)
        assert row['finish_us']==row['saved']*row['encoder_us']+52
    # Interrupt a transfer already underway. Only one reservation fits.
    stalled=rb.pipeline([3000000]*20,25,80,[6],[10000],0,{1:400})
    for row in stalled['scenarios']:
        assert row['first_drop']==7 and row['blocked_us']>=400000
        assert row['peak_queue']==1 and row['max_batch']==1
    # Thin segments, lease transitions, long stalls and per-call overhead.
    burst=rb.pipeline([3000000]*400,25,100,[1,16,32],[20000],1000,{0:1000,12:250})
    for row in burst['scenarios']:
        assert row['saved']+row['dropped']==400 and row['blocked_us']>0
        assert 1<=row['max_batch']<=min(5 if isinstance(row['batch_cap'],str) else row['batch_cap'],5)
    assert burst['scenarios'][0]['write_calls']>burst['scenarios'][-1]['write_calls']
    spike=rb.pipeline([1000]*100,25,80,[8],[40000],0,{}, {1:240000})
    for row in spike['scenarios']:
        assert row['dropped']==1 and row['first_drop']==7 and not row['blocked_us']
    larger=rb.recorder_segments(4,expanded=True)
    assert larger[0]==areas[0] and larger[1:]==[areas[1]-3*0x4cf000]*3
    recovered=rb.pipeline([1000]*100,25,80,[8],[40000],0,{}, {1:240000},expanded=True)
    assert all(row['saved']==100 and not row['dropped'] for row in recovered['scenarios'])
    f=tmp/'synthetic.MLV'
    f.write_bytes(struct.pack('<4sIQ12xI4x',b'VIDF',36,123,2))
    assert rb.movie(f)==([36],[123])
    assert next(rb.blocks(f,jpeg_sizes=True))[0]==2
    f.write_bytes(f.read_bytes()[:-1])
    try:
        rb.movie(f)
    except ValueError:
        pass
    else:
        raise AssertionError('accepted torn block')
    def packet(number,tick):
        return struct.pack('<4sIQI8xI',b'VIDF',40,tick,number,0)+b'\xff\xd8RAW\xff\xd9\0'
    f.write_bytes(packet(0,0)+packet(2,80000)+packet(3,80000)[:-2]+b'xx')
    integrity=rb.integrity([f],25)
    assert integrity['identical_neighbors']==integrity['number_errors']==integrity['cadence_gaps']==[1]
    assert integrity['bad_markers']==integrity['time_errors']==[2]
    # Combine prefix padding, rounded KiB rows and an overlapping exact tail.
    def vidf(i,t):
        return struct.pack('<4sIQI8xI',b'VIDF',2048,t,i,0)+bytes(2016)
    f.write_bytes(struct.pack('<4sI',b'NULL',4096)+bytes(4088)+
                  vidf(0,0)+vidf(1,40000)+vidf(2,160000))
    log="""A:/synthetic.MLV FHD-LJ92 saved=3 failed=0 write_fail=0 overruns=2
  session_ms=500 write_calls=2
  audio on=0
  writes_first(ms,offkB,kB,durms): 470,8,2,20
  writes_slow(ms,offkB,kB,durms): 100,0,4,100 450,4,4,350
LJBATCH 2 2 1af 20123 2048 2048
"""
    history=rb.service(f,log,25)
    assert history['missing_periods']==history['overruns']==2
    assert history['calls'][1]['duration_us']==20123
    assert history['exact_tail']['frames']==1 and history['exact_tail']['wall_us']==20123
    assert rb.service(f,log.split('LJBATCH')[0],25)['exact_tail'] is None
    assert len(history['slow_calls'])==1 and history['slow_calls'][0]['frames']==2
    for broken in (log+log,log.replace('450,4,4,350',''),log.replace('on=0','on=1'),
                   log.replace('2048 2048','2048 2047'),log.replace('470,8,2','470,8,4')):
        try:
            rb.service(f,broken,25)
        except ValueError:
            continue
        raise AssertionError('accepted inconsistent write history')
    timed=rb.pipeline([2016]*3,25,1,[8],[1000],500,{},capture_us=30000,history=history)
    assert timed['write_penalties_us']=={0:345404}
    for row in timed['scenarios']:
        # First block has a full 4KiB prefix, later ones total 4KiB each.
        assert row['finish_us']==31000+345404+row['bytes']+row['write_calls']*500
        assert row['peak_ring']==1 and not row['blocked_us']
    overlap=rb.pipeline([1000]*20,25,80,[8],[40000],0,{}, {0:200000},capture_us=1)
    assert all(row['first_drop']==6 for row in overlap['scenarios'])
    return dict(store_test_wall_us=rb.stats(elapsed),store=result.strip(),synthetic_bits=costs,
                simulation=report,pipeline=[steady,stalled,burst,spike,timed,overlap])


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as folder:
        result=check(Path(folder))
    if len(sys.argv)>1:
        Path(sys.argv[1]).write_text(json.dumps(result,indent=2))
    print('RAW benchmark checks passed. Allocator + reference median (host us):',
          result['store_test_wall_us']['p50'])
