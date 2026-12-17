"""Synthetic, deterministic checks of host replay and two independent card queues."""
from dataclasses import replace
from pathlib import Path
from copy import deepcopy
import hashlib
import os
import struct
import sys
import tempfile

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import rawbench as rb
import rawbench_trace as rt
import rawbench_stripe as stripe
import rawbench_huffman as huff


def reject(fn):
    try:
        fn()
    except ValueError:
        return
    raise AssertionError('invalid replay accepted')


def clip(tmp):
    path=tmp/'test.MLV'
    log=tmp/'test.log'
    pool=sum(rb.recorder_segments(2))
    lines=['test.MLV FHD-LJ92 captured=3 encoded=3 saved=3 failed=0 overruns=1 write_fail=0',
           'RPMETA 42 1 1920 1080 0 0 SD 1 0 0 0 6 2',
           'RP1 3 3 3 0 1 2 3 4 5 6 7 300000',
           f'RPENV 0 {pool} 8192 0 0 3 0 0']
    with path.open('wb') as f:
        f.write(struct.pack('<4sI8sQHHIHHIIII',b'MLVI',52,b'v2.0',1,0,1,0,33,0,3,0,25000,1000))
        for i,t in enumerate((0,40000,120000)):
            lines.extend([f'RPC {i} {t} 10000 0 1',
                          f'RPE {i} {t+10000} 0 25000 24000 2000 20000 50 4096 0 1',
                          f'RPW {i} {t+35000} 1000 8192 1 1 1'])
            f.write(struct.pack('<4sIQI8xI',b'VIDF',8192,t,i,4064)+bytes(4064)+bytes([i])*4096)
            f.write(struct.pack('<4sI8x',b'NULL',16))
    text='\n'.join(lines+['RPEND'])
    log.write_text(text)
    trace=rt.load(path,log)
    assert trace.measured['inferred']==1 and trace.frames[2].inferred
    assert trace.measured['peak_bytes']==8192 and trace.measured['peak_queue']==1
    assert rt.simulate(trace)['saved']==4
    segments=rb.recorder_segments(4,unaligned=True)+[32<<20,16<<20]
    areas='RPAREAS 4 '+' '.join(map(str,segments))
    expanded=text.replace('RPMETA',areas+'\nRPMETA').replace('6 2\n','6 6\n').replace(
        f'RPENV 0 {pool} ',f'RPENV 0 {sum(segments)} ')
    log.write_text(expanded)
    assert rt.load(path,log).grants==segments
    for bad in ('',areas+' 123',areas+'\n'+areas,areas.replace('16777216','16777215')):
        log.write_text(expanded.replace(areas,bad))
        reject(lambda:rt.load(path,log))
    for chunks in (12,17):
        layout=rb.recorder_segments(4,unaligned=True)+[(32<<20)-4096]*chunks
        spec='RPAREAS 4 '+' '.join(map(str,layout))
        log.write_text(text.replace('RPMETA',spec+'\nRPMETA').replace(
            '6 2\n',f'6 {len(layout)}\n').replace(f'RPENV 0 {pool} ',f'RPENV 0 {sum(layout)} '))
        if chunks==12:
            assert rt.load(path,log).grants==layout
        else:
            reject(lambda:rt.load(path,log))
    for old,new in [('8192 1 1','8191 1 1'), ('overruns=1','overruns=0'), ('RPEND',''),
                    ('RPE 1','RPE 0'), ('4096 0 1','4092 0 1'), ('RPC 2 120000','RPC 2 130000')]:
        log.write_text(text.replace(old,new))
        reject(lambda:rt.load(path,log))
    for pre in ((False,True) if hasattr(os,"posix_fallocate") else (False,)):
        result=stripe.experiment(path,[0,1,0],pre)
        assert result['sha256']==hashlib.sha256(path.read_bytes()).hexdigest()
    reject(lambda:stripe.experiment(path,[0,1,0],corrupt=True))
    reject(lambda:stripe.experiment(path,[0,1]))
    reject(lambda:stripe.experiment(path,[0,2,0]))


def entropy(tmp):
    # Two constant midpoint frames. Both predictor channels always emit zero.
    movie=tmp/'flat.MLV'
    w,h=1920,1080
    header=struct.pack('<4sI8sQHHIHHIIII',b'MLVI',52,b'v2.0',7,0,1,0,33,0,2,0,25000,1000)
    raw=struct.pack('<4sIQHH9i',b'RAWI',180,0,w,h,1,0,h,w,w*14//8,w*h*14//8,14,2048,16383)
    def segment(marker,body):
        return struct.pack('>HH',marker,len(body)+2)+body
    table=bytes([1])+bytes(16)
    jpeg=(bytes.fromhex('ffd8')+segment(0xffc4,bytes(1)+table+bytes([1])+table)
          +segment(0xffc3,struct.pack('>BHH',14,h,w//2)+bytes.fromhex('02011100021100'))
          +segment(0xffda,bytes.fromhex('0201000210010000'))+bytes(w*h//8)+bytes.fromhex('ffd9'))
    records=b''.join(struct.pack('<4sIQI8xI',b'VIDF',32+len(jpeg),i*40000,i,0)+jpeg for i in range(2))
    movie.write_bytes(header+raw+bytes(124)+records)
    result=huff.analyze(movie,14)
    assert result['chosen_format']==1 and result['alternate_votes']==0
    assert result['scan_only_MBps_25p']['alternative']==result['scan_only_MBps_25p']['canon']
    assert result['scan_only_MBps_25p']['trained']==w*h*25/8e6
    rounded=huff.analyze(movie,12)
    assert rounded['input_bits']==14 and rounded['bits']==12
    lower=raw[:-8]+struct.pack('<ii',512,4095)
    movie.write_bytes(header+lower+bytes(124)+records)
    reject(lambda:huff.analyze(movie,14))
    reject(lambda:huff.analyze(movie,12))  # midpoint 8192 exceeds declared range
    movie.write_bytes(header+raw[:-4]+bytes(128)+records)
    reject(lambda:huff.analyze(movie,14))


def check(tmp):
    clip(tmp)
    entropy(tmp)
    frames=[rt.Frame(i*40000,10000,3000000,30000,4000,21000) for i in range(100)]
    trace=rt.Trace(frames,[18<<20]*2,[dict(bytes=3000000,duration=60000)]*100,
                   [0]*100,dict(saved=100,trace_sha256='synthetic'))
    baseline=rt.simulate(trace)
    assert baseline['dropped'] and baseline['blocked_us'] and baseline['first_pressure_warning_us'] is not None
    dual=rt.Policy(second_mbps=60)
    parallel=rt.simulate(trace,dual,manifest=True)
    assert parallel['saved']==100 and not parallel['pinned_records']
    assert [i for i,_,_ in parallel['manifest']]==list(range(100))
    assert {lane for _,lane,_ in parallel['manifest']}=={0,1}
    assert sum(c['bytes'] for c in parallel['cards'])==sum(n for _,_,n in parallel['manifest'])
    for lane in range(2):
        for reason in ('short','disconnect','timeout'):
            result=rt.simulate(trace,replace(dual,fault=(lane,2,reason)),manifest=True)
            assert result['fault']==reason and result['pinned_records'] and not result['complete']
            assert [i for i,_,_ in result['manifest']]==list(range(result['saved']))
    reject(lambda:rt.simulate(trace,rt.Policy(fault=(1,1,'short'))))
    reject(lambda:rt.simulate(trace,rt.Policy(second_mbps=float('nan'))))
    slow=rt.simulate(trace,rt.Policy(second_mbps=5,batch='dual_limited'),manifest=True)
    assert slow['cards'][1]['calls']==sum(lane==1 for _,lane,_ in slow['manifest'])>0
    reject(lambda:rt.simulate(trace,rt.Policy(batch='dual_limited')))
    run=rt.sweep(trace,60)
    # Fixed 25p workload, two grants and a slow primary. Keep the lower
    # bounds independent of any report generated by the new simulator.
    for name,minimum in dict(baseline=76,tight=77,pressure=79,pressure_extra_ms=78,dual=100).items():
        row=run['simulated'][name]
        assert row['saved']>=minimum and row['dropped']<=100-minimum and row['complete']
    assert len(run['faults'])==6
    assert not rt.regressions(run,run)
    changed=deepcopy(run)
    changed['faults']['1_short']['pinned_records']=0
    assert rt.regressions(run,changed)==['1_short']
    changed=deepcopy(run)
    changed['simulated']['dual']['saved']-=1
    assert rt.regressions(run,changed)==['dual']
    changed['simulated']['pressure']['blocked_us']+=rt.PERIOD+1
    changed['simulated']['baseline']['finish_us']*=2
    del changed['simulated']['one']
    assert set(rt.regressions(run,changed))=={'baseline','pressure','dual','one'}
    changed['second_mbps']=59
    reject(lambda:rt.regressions(run,changed))
    # One gap exactly fits the full reservation. Never borrow the next lease.
    pinned=[rt.Record(0,0,rt.ALIGN+rt.MAXIMUM,9<<20)]
    for strategy in ('tight','wide','fifo'):
        assert rt.place([9<<20],(0,0),pinned,strategy)==(0,0,rt.ALIGN)
        assert rt.place([9<<20],(0,0),[replace(pinned[0],start=rt.MAXIMUM)],strategy) is None
    for phase in (24000,26000,28000,30000):
        for at in range(0,40000,100):
            elapsed=rt.encode_time(frames[0],at,rt.Policy(scheduler='window',phase_us=phase))
            launch=at+elapsed-frames[0].callback
            assert launch>=at+frames[0].ready and 2000<=(launch-phase)%40000<=10000
    table=huff.lengths([100000]+[1]*14)
    assert max(table)<=15 and table[0]==min(table) and sum(2**-n for n in table)<1
    reject(lambda:huff.lengths([1]*14))
    train=[[10]+[0]*14+[1,0,0,100,200]]*4
    validation=[[0]*14+[10]+[5,0,0,200,100]]*4
    result=huff.evaluate(train+validation,14)
    assert result['chosen_format']==1 and result['alternate_votes']==4
    assert result['category_code_lengths']==huff.lengths([40]+[0]*14)
    near=huff.evaluate([[0]*15+[1,0,0,100,99]]*2,14)
    assert near['margin_disagreements']==0 and near['sample_disagreements']==1
    print('Trace reconciliation, grant bounds, launch guards, dual failure ordering and Huffman holdout passed')


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp))
