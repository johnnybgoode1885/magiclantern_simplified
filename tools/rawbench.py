#!/usr/bin/env python3
"""5D4 recorder traces, storage sweeps and deterministic FIFO replay. Times in us."""
import argparse
from collections import deque, defaultdict
import importlib
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import time
import zlib

STAGES = 'dispatch open_begin header_done srm_done prime_done audio_done tasks notice close'.split()
FIELDS = {
    'RPC': 'frame at kick check ok'.split(),
    'RPE': 'frame at alloc total engine ready callback stop bytes depth attempts'.split(),
    'RPW': 'frame at duration bytes depth frames ok'.split(),
}
STALLS = (0, 10, 50, 100, 250, 500, 1000, 2000)


def stats(values, deadline=None):
    v = sorted(values)
    if not v:
        return {'n': 0}
    result = dict(n=len(v), mean=round(sum(v)/len(v), 3), maximum=v[-1], sum=sum(v))
    for q in (50, 95, 99):
        result[f'p{q}'] = v[(len(v)*q-1)//100]
    if deadline is not None:
        result['over_budget'] = sum(x > deadline for x in v)
    return result


def detail(lines):
    """Decode optional profiler extensions. Histograms give upper bounds."""
    result = {}
    hist = {}
    trend = []
    current = None
    for line in lines:
        if not line:
            raise ValueError('blank profile row')
        kind, *values = line.split()
        if kind == 'RPH':
            name, n, peak, hi, lo = values
            if name in hist or not name.isidentifier():
                raise ValueError('invalid metric name')
            current = {}
            hist[name] = (int(n),int(peak),(int(hi)<<32)+int(lo),current)
        elif kind == 'RPB':
            bucket,count = map(int,values)
            if current is None or not 0<=bucket<=32 or count<=0 or bucket in current:
                raise ValueError('invalid histogram bin')
            current[bucket]=count
        elif kind == 'RPENV':
            mode,pool,high,padding,skipped,attempts,failed,samples = map(int,values)
            if mode not in range(3) or 'mode' in result or min(pool,high,padding,skipped,failed,samples)<0 or failed>attempts:
                raise ValueError('invalid profile mode or counters')
            result.update(mode=('record','capture','encode')[mode],pool_bytes=pool,
                          peak_occupied_bytes=high,padding_bytes=padding,segment_tail_bytes=skipped,
                          attempts=attempts,failed_attempts=failed)
        elif kind == 'RPT':
            ms,cap,enc,saved,lost,depth,temp = map(int,values)
            if trend and ms<=trend[-1]['ms']:
                raise ValueError('nonmonotonic thermal samples')
            trend.append(dict(ms=ms,captured=cap,encoded=enc,saved=saved,lost=lost,
                              queue=depth,temperature_raw=temp))
        elif kind == 'RPCPU':
            wall,*nums=map(int,values)
            if not wall or len(nums)!=8:
                raise ValueError('invalid task accounting')
            total=sum(nums[:4])
            result['cpu']=dict(window_us=wall,accounted_us=total,
                coverage_ok=abs(total-wall)<=max(100,wall//100),
                tasks={name:dict(us=nums[i],intervals=nums[i+4],percent=round(100*nums[i]/wall,3))
                       for i,name in enumerate(('writer','capture','encoder','other'))})
        else:
            raise ValueError('unknown profile extension')
    if 'mode' not in result or len(trend)!=samples:
        raise ValueError('incomplete profiler extension')
    result['trend']=trend
    metrics={}
    for name,(n,peak,total,bins) in hist.items():
        if n<=0 or sum(bins.values())!=n or peak.bit_length()!=max(bins) or not peak<=total<=peak*n:
            raise ValueError('incomplete histogram '+name)
        row=dict(n=n,mean=round(total/n,3),maximum=peak,sum=total)
        seen=0
        for bucket,count in sorted(bins.items()):
            seen+=count
            for q in (50,95,99):
                if seen*100>=n*q:
                    row.setdefault(f'p{q}_upper',min(peak,(1<<bucket)-1))
        metrics[name]=row
    result['stage_us']=metrics
    return result


def cadence(times):
    return round((len(times)-1)*1e6/(times[-1]-times[0]),4) if len(times)>1 and times[-1]>times[0] else None


def capture_slots(rows, budget):
    """Lost cadence within the observed good capture window, including unnumbered slots."""
    gaps = []
    for a, b in zip(rows, rows[1:]):
        elapsed = (b['at'] - a['at']) & 0xffffffff
        if elapsed >= 1 << 31:
            raise ValueError('unordered capture samples')
        missing = int(elapsed / budget + 0.5) - 1
        if missing > 0:
            gaps.append(dict(before_frame=b['frame'], interval_us=elapsed, missing=missing))
    return dict(missing_periods=sum(g['missing'] for g in gaps), gaps=gaps)


def exposure_trace(lines):
    head = re.fullmatch(r'LJEXPOSURE count=(\d+) dropped=(\d+) frame,tick_us,raw_iso,auto_iso,tv,av', lines[0])
    if not head or not 2 <= int(head[1]) <= 64:
        raise ValueError('invalid exposure trace header')
    samples = []
    for line in lines[1:1+int(head[1])]:
        key, frame, tick, iso, auto, tv, av = line.split()
        tick = int(tick, 16)
        if key != 'LJEXP' or not 0 <= tick <= 0xffffffff:
            raise ValueError('invalid exposure sample')
        samples.append(dict(frame=int(frame), tick_us=tick, raw_iso=int(iso),
                            raw_auto_iso=int(auto), raw_tv=int(tv), raw_av=int(av)))
    if (len(samples) != int(head[1]) or samples[0]['frame'] != -1 or samples[-1]['frame'] != -2
            or any(b['frame'] <= a['frame'] for a,b in zip(samples, samples[1:-1]))):
        raise ValueError('incomplete or unordered exposure trace')
    return dict(dropped=int(head[2]), samples=samples)


def write_window(writes, budget):
    """One uninterrupted sequence of successful FIO calls. The clock is u32."""
    if not writes:
        return None
    if any(w['frames']<=0 or w['bytes']<=0 or w['duration']<0 for w in writes):
        raise ValueError('invalid write window')
    gaps=[]
    for a,b in zip(writes,writes[1:]):
        gap=(b['at']-a['at']-a['duration']) & 0xffffffff
        if gap>=1<<31:
            raise ValueError('overlapping or unordered video writes')
        gaps.append(gap)
    active=sum(w['duration'] for w in writes)
    wall=active+sum(gaps)
    n=sum(w['frames'] for w in writes)
    volume=sum(w['bytes'] for w in writes)
    # A long batch can be fast enough for its frame count while pinning
    # the entire span. Preserve both the blocking and amortized times.
    # Charge the gap before each subsequent batch to that batch. Count
    # only accumulated positive delay, resetting when the writer catches up.
    debt = peak = 0
    for w, gap in zip(writes, [0] + gaps):
        debt = max(0, debt + gap + w['duration'] - w['frames'] * budget)
        peak = max(peak, debt)
    return dict(calls=len(writes),frames=n,bytes=volume,active_us=active,wall_us=wall,
                peak_schedule_lag_us=round(peak, 3), end_schedule_lag_us=round(debt, 3),
                active_MBps=round(volume/active,4) if active else None,
                elapsed_MBps=round(volume/wall,4) if wall else None,
                required_MBps=round(volume/(n*budget),4),
                nominal_surplus_frames=round(n-wall/budget,4),
                inter_write_us=stats(gaps),batch_frames=stats(w['frames'] for w in writes),
                service_per_frame_us=stats((w['duration']/w['frames'] for w in writes),budget),
                slowest_call_us=max(w['duration'] for w in writes))


def writer_stalls(writes, captures, encodes, wait_header, samples):
    """Correlate observations inside the synchronous call. Never infer a device cause."""
    if wait_header is None:
        if samples:
            raise ValueError('orphan writer wait rows')
    else:
        if len(wait_header)!=3 or not all(0<=v<=0xffffffff for v in wait_header):
            raise ValueError('invalid writer wait counts')
        n,errors,full=wait_header
        if n!=len(samples) or n>96 or full not in (0,1) or (full and n!=96):
            raise ValueError('incomplete writer wait samples')
    by_call=defaultdict(list)
    last=-1
    for row in samples:
        if len(row)!=5 or not all(0<=v<=0xffffffff for v in row):
            raise ValueError('invalid writer wait row')
        i,age,state,code,obj=row
        if (i<last or i>=len(writes) or not 250000<=age<=writes[i]['duration'] or
            (i==last and age-by_call[i][-1]['age_us']<100000) or
            (not state&1 and (code or obj))):
            raise ValueError('writer wait sample outside its call')
        by_call[i].append(dict(age_us=age,state=state,waiting=bool(state&1),
                               wait_code=code,wait_value=obj))
        last=i
    stalls=[]
    for i,w in enumerate(writes):
        if w['duration']<250000:
            continue
        def during(t):
            return ((t-w['at']) & 0xffffffff)<w['duration']
        stalls.append(dict(index=i,first_frame=w['frame'],frames=w['frames'],
                           duration_us=w['duration'],bytes=w['bytes'],ok=bool(w['ok']),
                           queue_at_return=w['depth'],
                           capture_starts=sum(during(c['at']) for c in captures),
                           encode_completions=sum(during(e['at']+e['total']) for e in encodes),
                           samples=by_call[i]))
    return dict(calls=stalls,sampling=wait_header is not None,
                errors=wait_header[1] if wait_header else None,
                truncated=bool(wait_header[2]) if wait_header else None)


FAILURE_REASONS = ('no_engine', 'no_phase', 'not_ready', 'expired_window',
                   'no_completion', 'engine_error', 'missing_soi', 'missing_eoi',
                   'wrong_raster', 'wrong_dht', 'white_mismatch')


def encoder_failures(meta, captures, encodes, counts, total, rows):
    """Separate failed attempts from failed frames and truncated traces."""
    complete = (counts[0]==len(captures) and counts[1]==len(encodes)
                and meta.get('mode') in ('record','encode'))
    published = {e['frame']:e['attempts'] for e in encodes}
    unmatched = ([c['frame'] for c in captures if c['ok'] and c['frame'] not in published]
                 if complete else None)
    if total is None:
        if rows:
            raise ValueError('orphan encoder failure rows')
        return dict(unpublished=unmatched,attempts=None,truncated=None)
    if not 0<=total<=0xffffffff or total!=meta.get('failed_attempts') or len(rows)!=min(total,32):
        raise ValueError('encoder failure count mismatch')
    failures=[]
    last=-1
    previous=0
    for row in rows:
        if len(row)!=11 or not all(0<=x<=0xffffffff for x in row):
            raise ValueError('invalid encoder failure row')
        f,n,at,duration,reason,drain,phase,kick,wait,wakes,error=row
        if (f>=counts[0] or f<last or n!=(previous+1 if f==last else 1) or
                n>3 or (f in published and n>=published[f]) or reason>=len(FAILURE_REASONS)
                or drain>1 or wait>duration):
            raise ValueError('inconsistent encoder failure row')
        failures.append(dict(frame=f,attempt=n,at_us=at,duration_us=duration,
                             reason=FAILURE_REASONS[reason],draining=bool(drain),
                             phase_us=None if phase==0xffffffff else phase,
                             kick_age_us=None if kick==0xffffffff else kick,
                             wait_us=wait,completion_wakes=wakes,engine_error=error,
                             recovered=(f in published) if complete else None))
        last,previous=f,n
    return dict(unpublished=unmatched,attempts=failures,truncated=total-len(rows))


def profile(lines, budget):
    counts = list(map(int, lines[0].split()[1:]))
    if len(counts) != 12 or min(counts) < 0 or lines[-1] != 'RPEND':
        raise ValueError('incomplete RP1 trace')
    rows = {k: [] for k in FIELDS}
    extensions=[]
    calibration=None
    wait_header=None
    wait_samples=[]
    failure_total=None
    failures=[]
    for line in lines[1:-1]:
        if line.startswith('RPFAILS '):
            if failure_total is not None:
                raise ValueError('duplicate encoder failure counts')
            failure_total=int(line.split(' ',1)[1])
            continue
        if line.startswith('RPFAIL '):
            failures.append(list(map(int,line.split()[1:])))
            continue
        if line.startswith('RPWAIT '):
            if wait_header is not None:
                raise ValueError('duplicate writer wait counts')
            wait_header=list(map(int,line.split()[1:]))
            continue
        if line.startswith('RPWS '):
            wait_samples.append(list(map(int,line.split()[1:])))
            continue
        if line.startswith(('RPENV ','RPH ','RPB ','RPT ','RPCPU ')):
            extensions.append(line)
            continue
        if line.startswith('RPCAL '):
            _,n,total=line.split()
            if int(n)!=256 or calibration is not None:
                raise ValueError('invalid calibration')
            calibration=int(total)/256
            continue
        key, *words = line.split()
        if key not in rows or len(words) != len(FIELDS[key]):
            raise ValueError('invalid profile row')
        vals = list(map(int, words))
        if min(vals) < 0 or max(vals) > 0xffffffff:
            raise ValueError('invalid counter')
        rows[key].append(dict(zip(FIELDS[key], vals)))
    for key, n in zip(rows, counts):
        if len(rows[key]) != min(n, 384):
            raise ValueError('missing samples in '+key)
    cap, enc, wr = rows.values()
    t = dict(zip(STAGES, counts[3:]))
    good = [r for r in cap if r['ok']]
    if good:
        t['first_capture'] = good[0]['at']
    if enc:
        t['first_encoded'] = enc[0]['at'] + enc[0]['total']
    if wr:
        t['first_write'] = wr[0]['at']
        first = next((r for r in wr if r['ok']), None)
        if first:
            t['first_saved'] = first['at'] + first['duration']
    metrics = {}
    for kind, samples in rows.items():
        for field in FIELDS[kind][2:]:
            if field not in ('ok', 'depth', 'bytes', 'attempts', 'frames'):
                metrics[kind+'.'+field] = stats((r[field] for r in samples), budget)
    metrics['capture_interval'] = stats(((b['at']-a['at']) & 0xffffffff for a,b in zip(good,good[1:])),budget)
    ready = {r['frame']: r['at']+r['kick']+r['check'] for r in cap if r['ok']}
    metrics['encoder_queue'] = stats((r['at']-ready[r['frame']] for r in enc
                                      if r['frame'] in ready),budget)
    encoded = {r['frame']: r['at']+r['total'] for r in enc}
    metrics['writer_queue_first_in_batch'] = stats((r['at']-encoded[r['frame']] for r in wr
                                                    if r['frame'] in encoded),budget)
    valid = [r for r in wr if r['ok']]
    window=write_window(wr,budget) if len(valid)==len(wr) else None
    if window:
        metrics['RPW.per_frame']=window['service_per_frame_us']
    elapsed = sum(r['duration'] for r in valid)
    # Rates use observed events. The writer can retire several frames at once.
    metrics['encode_without_allocation'] = stats((r['total'] - r['alloc'] for r in enc), budget)
    metrics['retry_overhead_and_setup'] = stats((r['total'] - r['alloc'] - r['engine']
                                                  for r in enc if r['attempts'] > 1))
    rates=dict(capture=cadence([v['at'] for v in good]),
               encode=cadence([v['at']+v['total'] for v in enc]))
    duration=valid[-1]['at']+valid[-1]['duration']-good[0]['at'] if valid and good else 0
    rates['saved_including_drain']=round(sum(v['frames'] for v in valid)*1e6/duration,4) if duration>0 else None
    meta=detail(extensions) if extensions else {}
    return dict(**meta,encoder_failures=encoder_failures(meta,cap,enc,counts,failure_total,failures),
                observed_fps=rates,capture_slots=capture_slots(good,budget),start_us=t,trace_calibration_us_per_frame=calibration,
                startup_stage_us={k:t[k]-t[a] for a,k in zip(STAGES,STAGES[1:-1])}, dropped_samples=dict(zip(rows,[max(n-384,0) for n in counts[:3]])),
                writer_stalls=writer_stalls(wr,cap,enc,wait_header,wait_samples),
                latency_us=metrics, write_window=window, frame_bytes=stats(r['bytes'] for r in enc),
                write_bytes=stats(r['bytes'] for r in valid),
                batch_depth=stats(r['depth'] for r in wr),
                write_failures=len(wr)-len(valid), capture_failures=sum(not r['ok'] for r in cap),
                active_MBps=round(sum(r['bytes'] for r in valid)/elapsed,3) if elapsed else None)


def sweep(lines):
    _, kind, card, limit, timer, opened, closed, count = lines[0].split()
    if len(lines)!=int(count)+2 or not lines[-1].startswith('RBEND '):
        raise ValueError('incomplete RB1 sweep')
    groups = defaultdict(list)
    failed = 0
    for row in lines[1:-1]:
        tag, n, off, us, ok = row.split()
        if tag!='RBS' or ok not in ('0','1'):
            raise ValueError('bad sweep row')
        if int(ok):
            groups[n+'+'+off].append(int(us))
        else:
            failed += 1
    return dict(kind=kind,card=card,max_bytes=int(limit),timer_1001_calls_us=int(timer),
                open_us=int(opened),close_us=int(closed),failed=failed,result=lines[-1][6:],
                groups={key:dict(us=stats(v),MBps=round(int(key.split('+')[0])*len(v)/sum(v),3)
                                 if sum(v) else None) for key,v in groups.items()})


def analyze(text, fps=25):
    lines = text.splitlines()
    # Legacy writes_first and writes_slow are biased subsets. Never derive percentiles from them.
    summaries = [dict((k,int(v)) for k,v in re.findall(r'\b(\w+)=([0-9]+)\b', line))
                 for line in lines if ' FHD-LJ92 ' in line]
    report = dict(fps=fps, sessions=summaries, profiles=[], sweeps=[])
    session = -1
    fields = 'format width height x y card verify prewrite sound meter ring areas'.split()
    for i,line in enumerate(lines):
        if ' FHD-LJ92 ' in line:
            session += 1

        if line.startswith(('  standby=', '  prime_us=', '  prewrite=')) and session >= 0:
            startup = summaries[session].setdefault('startup', {})
            startup.update({k: int(v) for k,v in re.findall(r'\b(\w+)=(\d+)\b', line)})
        if line.startswith(('  shoot_before=', '  shoot_result=')) and session >= 0:
            allocation = summaries[session].setdefault('allocation', {})
            allocation.update({k: int(v) for k,v in re.findall(r'\b(shoot_\w+|srm_us)=(\d+)\b', line)})
            result = re.search(r'\bshoot_result=(\w+)', line)
            if result:
                allocation['shoot_result'] = result.group(1)
        if line.startswith('  audio on=') and session >= 0:
            summaries[session]['audio'] = {
                k: int(v, 16 if k == 'err' else 10)
                for k, v in re.findall(r'\b(\w+)=(-?[0-9a-fA-F]+)\b', line)}
        if line.startswith('LJEXPOSURE ') and session >= 0:
            summaries[session]['exposure'] = exposure_trace(lines[i:i+65])
        if line.startswith(('RP1 ','RB1 ')):
            trace = line.startswith('RP1 ')
            end = 'RPEND' if trace else 'RBEND '
            j = next((j for j in range(i+1,len(lines)) if lines[j].startswith(end)),len(lines))
            block = lines[i:j+1]
            if trace:
                record = profile(block,1e6/fps)
                record['session'] = session if session >= 0 else None
                if i and lines[i-1].startswith('RPMETA '):
                    _, stamp, *values = lines[i-1].split()
                    if len(values)!=len(fields):
                        raise ValueError('invalid recorder settings')
                    record['request_ms'] = int(stamp)
                    record['settings'] = {k: v if k=='card' else int(v)
                                          for k,v in zip(fields,values)}
                    mods=[]
                    for j in range(i-2,-1,-1):
                        if not lines[j].startswith('RPMOD '):
                            break
                        mods.append(lines[j][6:])
                    opt=i-2-len(mods)
                    if opt>=0 and lines[opt].startswith('RPOPT '):
                        batch,pre,settings,remaining=map(int,lines[opt].split()[1:])
                        record['settings'].update(batch=batch,pre=pre,settings_log=settings,remaining=remaining)
                    pressure=table_advice=0
                    if opt>0 and lines[opt-1].startswith('RPPOLICY '):
                        pressure,table_advice=map(int,lines[opt-1].split()[1:])
                        if pressure not in (0,1) or table_advice not in (0,1):
                            raise ValueError('invalid writer or table policy')
                    record['settings'].update(pressure=pressure,table_advice=table_advice)
                    record['settings']['modules']=sorted(mods)
                    record['settings']['mode']=record.get('mode','record')
                report['profiles'].append(record)
            else:
                report['sweeps'].append(sweep(block))
    if not any((summaries,report['profiles'],report['sweeps'])):
        raise ValueError('no recognized benchmarks')
    return report


def blocks(path, payload=False, *, jpeg_sizes=False, offsets=False):
    length = path.stat().st_size
    with path.open('rb') as f:
        while f.tell()<length:
            pos = f.tell()
            header = f.read(8)
            if len(header)!=8:
                raise ValueError('partial block')
            tag, n = struct.unpack('<4sI',header)
            if n<8 or pos+n>length:
                raise ValueError('bad block length')
            if tag==b'VIDF':
                if n<=32:
                    raise ValueError('short VIDF')
                tick, number, pad = struct.unpack('<QI8xI',f.read(24))
                if pad>=n-32:
                    raise ValueError('bad frame offset')
                data=None
                if payload:
                    if n-32-pad>16<<20:
                        raise ValueError('oversized LJ92 payload')
                    f.seek(pad,1)
                    data=f.read(n-32-pad)
                    if len(data)!=n-32-pad:
                        raise ValueError('short frame')
                yield (n-32-pad if jpeg_sizes else n),tick,number,(pos if offsets else data)
            f.seek(pos+n)

def movie(path):
    sizes, times = [], []
    for n,tick,_,_ in blocks(path):
        sizes.append(n)
        times.append(tick)
    if not sizes:
        raise ValueError('no VIDF data')
    return sizes, times


def integrity(paths,fps):
    """Stream camera LJ92 blocks in caller-supplied piece order, without decoding."""
    last=prev_tick=digest=None
    count=0
    errors={k:[] for k in ('bad_markers','number_errors','time_errors','cadence_gaps','identical_neighbors')}
    for path in paths:
        for _,tick,num,payload in blocks(path,True):
            if last is not None:
                if num!=last+1:
                    errors['number_errors'].append(count)
                if tick<=prev_tick:
                    errors['time_errors'].append(count)
                if tick-prev_tick>1.5e6/fps:
                    errors['cadence_gaps'].append(count)
            scan=payload.rstrip(b'\0')
            if len(payload)-len(scan)>3 or not scan.startswith(b'\xff\xd8') or not scan.endswith(b'\xff\xd9'):
                errors['bad_markers'].append(count)
            current=hashlib.sha256(scan).digest()
            if current==digest:
                errors['identical_neighbors'].append(count)
            last,prev_tick,digest=num,tick,current
            count+=1
    if not count:
        raise ValueError('no video frames')
    return dict(frames=count,**errors)


def simulate(sizes, fps, speed, capacity, stall_ms, stall_at=0, extra=None):
    """Serial FIFO. Retain each whole block until its write completes."""
    pending = deque()
    used = peak = lost = finish = 0
    events = dict(extra or {})
    events[stall_at] = events.get(stall_at,0)+stall_ms
    waits = []
    # Finish times belong to queued blocks. A service interruption delays
    # every unfinished completion and every not-yet-started transfer.
    for i,n in enumerate(sizes):
        at = round(i*1e6/fps)
        while pending and pending[0][0]<=at:
            used -= pending.popleft()[1]
        delay = events.get(i,0)*1000
        if delay:
            for entry in pending:
                entry[0] += delay
                if entry[2] >= at:
                    entry[2] += delay
                    waits[entry[3]] += delay
            finish = max(at,finish)+delay
        if used+n>capacity:
            lost += 1
            continue
        begin = max(at,finish)
        finish = begin+math.ceil(n/speed)
        pending.append([finish,n,begin,len(waits)])
        waits.append(begin-at)
        used += n
        peak = max(peak,used)
    return dict(stall_ms=sum(events.values()), peak_bytes=peak, dropped=lost,
                drain_us=max(0,finish-round(len(sizes)*1e6/fps)), queue_us=stats(waits))


def replay(sizes, fps, speed, mib, stalls=STALLS):
    return dict(frames=len(sizes),fps=fps,required_MBps=sum(sizes)*fps/1e6/len(sizes),
                service_MBps=speed,capacity_MiB=mib,block_bytes=stats(sizes),
                scenarios=[simulate(sizes,fps,speed,mib<<20,d) for d in stalls])


def health(report):
    p=report['profiles'][-1]
    counts = {key:p[key] for key in ('capture_failures','write_failures')}
    index=p.get('session')
    if index is None or index!=len(report['sessions'])-1:
        raise ValueError('latest recording needs its own session summary and profile')
    summary=report['sessions'][index]
    for key in ('failed','overruns','cap_stalls','write_fail','saved','captured','encoded'):
        if key not in summary:
            raise ValueError('missing recording counter '+key)
    counts.update({k:summary[k] for k in ('failed','overruns','cap_stalls','write_fail')})
    output={'record':'saved','capture':'captured','encode':'encoded'}[p.get('mode','record')]
    if p.get('settings',{}).get('pre'):
        raise ValueError('PRE deliberately retires frames, use a normal take for comparison')
    counts['unsaved']=max(0,summary['captured']-summary[output],summary['encoded']-summary[output])
    counts['empty']=int(not summary[output])
    if 'capture_slots' in p:
        counts['missing_capture_periods'] = p['capture_slots']['missing_periods']
    if output == 'saved' and p.get('settings', {}).get('sound'):
        audio = summary.get('audio', {})
        counts['audio_missing'] = int(not (audio.get('on') and audio.get('AUDF') and audio.get('bytes_out')))
        counts['audio_drops'] = audio.get('drops', 0)
        counts['audio_error'] = audio.get('err', 0)
    return counts


def compare(before, after, tolerance, factor=None):
    """Fail closed on unmatched captures. Timing tolerance never hides data loss."""
    if before['fps']!=after['fps']:
        raise ValueError('different frame budgets')
    def metrics(report):
        if not report['profiles']:
            raise ValueError('comparison requires RP1 traces')
        p=report['profiles'][-1]
        if any(p['dropped_samples'].values()):
            raise ValueError('comparison requires untruncated traces')
        if not p.get('settings'):
            raise ValueError('recording settings missing, collect new traces')
        out={k:v for k,v in p['start_us'].items() if k in ('first_capture','first_encoded','first_saved','notice')}
        for name,row in p['latency_us'].items():
            if row['n']:
                out[name+'.p99']=row['p99']
                # A single multi-second freeze can be invisible at p99.
                if name in ('RPW.duration','RPE.alloc','capture_interval'):
                    out[name+'.maximum']=row['maximum']
        return out
    a,b=metrics(before),metrics(after)
    settings=[r['profiles'][-1]['settings'] for r in (before,after)]
    diffs={k for k in settings[0].keys() | settings[1].keys()
           if settings[0].get(k)!=settings[1].get(k)}
    for key in ('format','verify','sound','clocks_per_line','lines_per_frame'):
        if before.get('settings',{}).get(key)!=after.get('settings',{}).get(key):
            diffs.add(key)
    if factor:
        if diffs!={factor}:
            raise ValueError('expected only '+factor+' to change, got '+str(sorted(diffs)))
        diffs.clear()
    if diffs:
        raise ValueError('unmatched settings: '+', '.join(sorted(diffs)))
    base,current=health(before),health(after)
    failures=[k for k,v in current.items() if v]
    target={'record':'first_saved','capture':'first_capture','encode':'first_encoded'}[settings[1].get('mode','record')]
    if not failures and ((factor!='mode' and a.keys()!=b.keys()) or target not in b):
        raise ValueError('incomplete or unmatched stages')
    rows={k:dict(before_us=a[k],after_us=b[k],delta_us=b[k]-a[k]) for k in a if k in b}
    return dict(tolerance_percent=tolerance,metrics=rows,health_before=base,health_after=current,
                factor=factor,settings=settings,observed_fps=[r['profiles'][-1].get('observed_fps') for r in (before,after)],
                failures=failures,increases=[k for k in rows if b[k]>a[k]*(1+tolerance/100)])


def fetch(request,ctrl):
    code,meta,data=request(ctrl.bridge.RAWUSB_OPCODE,0x52415718,download=True)
    if code!=0x2001 or not data or meta!=struct.pack('<II',len(data),zlib.crc32(data)):
        raise RuntimeError('recorder log unavailable or corrupt (USB limit 512 KiB)')
    return data


def campaign(out, count):
    ctrl = importlib.import_module('5d4_control')
    out.mkdir(parents=True, exist_ok=False)
    previous=b""
    for i in range(count):
        with ctrl.session() as request:
            state = ctrl.remote(request,'status')
            if (not all(state[k] for k in ('live_view','movie_mode','raw_enabled','recorder'))
                    or state['format']!=1 or any(state[k] for k in ('busy','pending','menu'))):
                raise RuntimeError('select movie LV, 1080p25, Canon 14-bit, close menus and wait for idle')
            if len(previous)>384*1024:
                raise RuntimeError('archive RAW4K.LOG before testing (USB limit 512 KiB)')
            # Cached camera uptime brackets acceptance without any file access.
            before=ctrl.run(request)
            start=before['uptime_ms']
            ctrl.remote(request,'test-take')
            accepted=ctrl.run(request)['uptime_ms']
            # The camera owns the stop deadline. Leave USB idle during the timed take.
            time.sleep(15)
            for _ in range(60):
                state = ctrl.remote(request,'status')
                if not state['busy'] and not state['pending']:
                    break
                time.sleep(1)
            else:
                raise RuntimeError('recorder still busy, stopping campaign')
            after=ctrl.run(request)
            data=fetch(request,ctrl)
        if not data.startswith(previous) or len(data)==len(previous):
            raise RuntimeError('missing or stale log after recording')
        path = out/f'take-{i+1}.log'
        appended=data[len(previous):]
        # On the first run historical sessions can precede the new one.
        marker=appended.rfind(b' FHD-LJ92 ')
        if marker<0:
            raise RuntimeError('missing or stale session')
        chunk=appended[appended.rfind(b'\n',0,marker)+1:]
        report = analyze(chunk.decode('ascii','replace'))
        if len(report['profiles'])!=1 or len(report['sessions'])!=1:
            raise RuntimeError('missing new profiler data')
        if report['profiles'][0].get('mode','record')!='record':
            raise RuntimeError('RAM test cannot substitute for a saved take')
        stamp=report['profiles'][0].get('request_ms')
        window=(accepted-start)&0xffffffff
        if stamp is None or window>15000 or ((stamp-start)&0xffffffff)>window:
            raise RuntimeError('missing or stale recording timestamp')
        path.write_bytes(chunk)
        previous=data
        fields = ('uptime_ms','live_view','shutter_count','shutter_plus_lv','iso','iso_auto',
                  'shutter','aperture','ae_eighths','efic_temp_raw','assert_count')
        report['standby'] = {label:{k:s[k] for k in fields if k in s}
                             for label,s in [('before',before),('after',after)]}
        report['settings']=state
        report['profiles'][0]['settings']['usb']='connected'
        path.with_suffix('.json').write_text(json.dumps(report,indent=2))
        if any(health(report).values()):
            raise RuntimeError('failed recording, stopping campaign')


def service(path, log, fps):
    """Join first/slow KiB logs to the exact trailing LJBATCH records.
    Require a complete partition of a single video-only LJ92 take."""
    sessions=re.split(r'(?m)^(?=\S+ FHD-LJ92 )',log)
    matches=[]
    for session in sessions:
        header=re.match(r'(\S+\.MLV) FHD-LJ92 ',session,re.I)
        if header:
            name=Path(header[1]).name.upper()
            if path.name.upper()==name or path.name.upper().endswith('_'+name):
                matches.append(session)
    if len(matches)!=1:
        raise ValueError('need one matching LJ92 session')
    session=matches[0]
    def field(key):
        m=re.search(r'\b'+key+r'=(\d+)\b',session)
        if not m:
            raise ValueError('missing '+key)
        return int(m[1])
    if field('audio on') or field('write_fail') or field('failed'):
        raise ValueError('requires video-only successful writes')
    sizes,times=movie(path)
    if len(sizes)!=field('saved') or any(b<=a for a,b in zip(times,times[1:])):
        raise ValueError('invalid clip count or timestamps')
    prefix=[0]
    for n in sizes:
        prefix.append(prefix[-1]+n)
    base=path.stat().st_size-prefix[-1]
    # Reject intervening metadata, multiple pieces and nonconsecutive IDs.
    for i,(_,_,num,offset) in enumerate(blocks(path,offsets=True)):
        if num!=i or offset!=base+prefix[i]:
            raise ValueError('expected contiguous VIDFs starting at frame zero')
    by_offset={(base+x)//1024:i for i,x in enumerate(prefix[:-1])}
    if len(by_offset)!=len(sizes):
        raise ValueError('ambiguous KiB offsets')
    rows={}
    for values in re.findall(r'(?m)^\s*writes_(?:first|slow)\([^\n]*?\):([^\n]*)',session):
        for entry in values.split():
            end,off,kib,ms=map(int,entry.split(','))
            if off<base//1024 and (off+kib)*1024<=base:
                continue  # prefix warm-up
            start=by_offset.get(off)
            if start is None or start in rows or ms<0 or end<ms:
                raise ValueError('bad write offset or time')
            candidates=[j for j in range(start+1,min(start+128,len(sizes))+1)
                        if (prefix[j]-prefix[start])//1024==kib]
            if len(candidates)!=1:
                raise ValueError('unmatched write length')
            rows[start]=(candidates[0],ms*1000,'ms')
    starts={}
    for line in session.splitlines():
        if not line.startswith('LJBATCH '):
            continue
        _,a,b,tick,us,n,wrote=line.split()
        a,b,us,n,wrote=map(int,(a,b,us,n,wrote))
        if not 0<=a<=b<len(sizes) or prefix[b+1]-prefix[a]!=n or n!=wrote or us<=0:
            raise ValueError('invalid trailing batch')
        if a in rows:
            stop,rounded,unit=rows[a]
            # The outer timer includes headers and logging around FIO.
            if unit!='ms' or stop!=b+1 or rounded+1000<us:
                raise ValueError('inconsistent overlapping trace')
        if not re.fullmatch(r'[0-9a-fA-F]{1,8}',tick):
            raise ValueError('bad batch start clock')
        starts[a]=int(tick,16)
        rows[a]=(b+1,us,'us')
    if len(rows)!=field('write_calls'):
        raise ValueError('incomplete write history')
    calls=[]
    cursor=0
    for start,(stop,us,unit) in sorted(rows.items()):
        if cursor!=start:
            raise ValueError('gap or overlap in video writes')
        cursor=stop
        calls.append(dict(first=start,frames=stop-start,bytes=prefix[stop]-prefix[start],
                          duration_us=us,precision=unit))
    if cursor!=len(sizes):
        raise ValueError('missing final writes')
    # Only exact, consecutive tail calls share an unambiguous clock.
    # Legacy millisecond rows time a wider region and cannot fill holes.
    tail=[]
    for call in reversed(calls):
        if call['first'] not in starts:
            break
        tail.append(dict(at=starts[call['first']],duration=call['duration_us'],
                         frames=call['frames'],bytes=call['bytes']))
    tail.reverse()
    def throughput(items):
        elapsed=sum(x['duration_us'] for x in items)
        return round(sum(x['bytes'] for x in items)/elapsed,3) if elapsed else None
    slow=[x for x in calls if x['duration_us']>=250000]
    fast=[x for x in calls if x['duration_us']<250000]
    gaps=[dict(before_frame=i,interval_us=b-a,missing=int((b-a)*fps/1e6+0.5)-1)
          for i,(a,b) in enumerate(zip(times,times[1:]),1) if (b-a)*fps>=1500000]
    return dict(frames=len(sizes),fps=fps,required_MBps=round(prefix[-1]*fps/len(sizes)/1e6,3),
                active_MBps=throughput(calls),under_250ms_MBps=throughput(fast),
                exact_tail=write_window(tail,1e6/fps),
                slow_calls=slow,overruns=field('overruns'),cadence_gaps=gaps,
                missing_periods=sum(g['missing'] for g in gaps),calls=calls)


def recorder_segments(grants, reserve_audio=False, unaligned=False, *, legacy=False, expanded=False):
    """Usable bytes with equal grants, rounded inward like record_lj_session."""
    folder=Path(__file__).resolve().parent.parent/'modules/raw_video/mlv_lite'
    body=(folder/'mlv_lite_5d4.c').read_text()
    recorder=(folder/'fhd_lj.h').read_text()
    def constant(src,key):
        return int(re.search(r'^#define '+key+r' (0x[\da-fA-F]+|\d+)',src,re.M)[1],0)
    if not 1<=grants<=constant(body,'SRM_MAX_GRANTS'):
        raise ValueError('invalid grant count')
    total=constant(body,'SRM_GRANT_BYTES')
    align=constant(recorder,'LJ_ALIGN')
    if total%align:
        raise ValueError('unexpected grant alignment')
    usable=total-(align if unaligned else 0)
    thumb=int(re.search(r'thumb_bytes = (0x[\da-fA-F]+)',recorder)[1],0)
    ring=align+((thumb+align-1)//align)*align
    geometry=(folder/'fhd_lj_geometry.h').read_text()
    w,h=map(int,re.search(r'LJ_CAPTURE_W = (\d+), LJ_CAPTURE_H = (\d+)',geometry).groups())
    packed=w*14//8*h
    stride=5<<20 if legacy else (packed+65536+align-1)//align*align
    first=usable-ring-(constant(recorder,'LJ_RING_BASE')+1)*stride
    audio=constant(recorder,'LJ_AUD_BUF')
    if reserve_audio and first>(16<<20)+audio:
        first-=audio
    if expanded:
        if legacy or grants!=4:
            raise ValueError('expanded ring requires four current grants')
        usable-=stride*((constant(recorder,'LJ_RING_MAX')-constant(recorder,'LJ_RING_BASE'))//(grants-1))
    return [first]+[usable]*(grants-1)


def pipeline(sizes, fps, speed, segments, encoders, overhead, pauses, spikes=None, capture_us=0, history=None, *, segment_bytes=None, expanded=False):
    """Replay padded JPEG sizes with real placement and span selection."""
    import os
    import subprocess
    import tempfile

    spikes=spikes or {}
    capacity=segment_bytes if segment_bytes is not None else [m<<20 for m in segments]
    if (not sizes or not 1<=fps<=1000 or not 0<=capture_us<=int(1e6/fps) or not 0.01<=speed<=100000 or
        not capacity or len(capacity)>32 or min(capacity)<1 or max(capacity)<6<<20 or
        sum(capacity)>1024<<20 or not encoders or not 1<=min(encoders)<=max(encoders)<=10000000 or
        not 0<=overhead<=10000000 or
        any(not 0<=i<len(sizes) or not 0<=d<=10000000 for i,d in spikes.items()) or
        any(not 0<=i<len(sizes) or not 0<=d<=3600000 for i,d in pauses.items())):
        raise ValueError('invalid replay parameters or no usable output segment')
    tools=Path(__file__).resolve().parent
    src=(tools.parent/'modules/raw_video/mlv_lite/fhd_lj.h').read_text()
    names=('RING_MAX','QMAX','ALIGN','OUTMAX','RUN_MAX')
    limits={key:int(re.search(r'^#define LJ_'+key+r' (0x[\da-fA-F]+|\d+)',src,re.M)[1],0)
            for key in names}
    if not expanded:
        limits['RING_MAX']=int(re.search(r'^#define LJ_RING_BASE (\d+)',src,re.M)[1])
    if min(sizes)<1 or max(sizes)>limits['OUTMAX']:
        raise ValueError('payload outside LJ92 reservation')
    penalties={}
    if history:
        if history['frames']!=len(sizes):
            raise ValueError('mismatched service history')
        for call in history['slow_calls']:
            # Model only excess delay, once the corresponding output is written.
            penalties[call['first']]=max(0,call['duration_us']-overhead-math.ceil(call['bytes']/speed))
    if len(penalties)>40 or any(d>0xffffffff for d in penalties.values()):
        raise ValueError('excessive slow write history')
    data=' '.join(map(str,capacity))+f'\n{len(penalties)}\n'
    data+=''.join(f'{i} {d}\n' for i,d in sorted(penalties.items()))
    data+=''.join(f'{n} {pauses.get(i,0)} {spikes.get(i,0)}\n' for i,n in enumerate(sizes))
    rows=[]
    with tempfile.TemporaryDirectory() as tmp:
        exe=Path(tmp)/'pipeline'
        flags=['-std=c11','-Wall','-Wextra','-Werror','-O2']
        if os.environ.get('SANITIZE'):
            flags+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
        subprocess.run([os.environ.get('CC','cc'),*flags,
                        *(f'-DLJ_{k}={v}' for k,v in limits.items()),
                        tools/'rawbench_pipeline.c','-lm','-o',exe],check=True)
        for us in encoders:
            for cap in (1,2,4,6,2*limits['RUN_MAX'],0xffffffff,0):
                header=f'{len(sizes)} {len(capacity)} {cap} {overhead} {us} {speed} {fps} {capture_us}\n'
                row=json.loads(subprocess.check_output([exe],input=header+data,text=True,timeout=30))
                rows.append(dict(encoder_us=us,batch_cap="recovery" if cap==0xffffffff else cap or "adaptive",**row))
    return dict(frames=len(sizes),fps=fps,service_MBps=speed,segments_MiB=[n/(1<<20) for n in capacity],segment_bytes=capacity,
                capture_us=capture_us,write_penalties_us=penalties,
                call_us=overhead,encoder_spikes_us=spikes,pauses_ms=pauses,limits=limits,scenarios=rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest='cmd',required=True)
    for command in ('report','simulate','pipeline'):
        p = sub.add_parser(command)
        p.add_argument('--fps',type=float,default=25)
        if command=='report':
            p.add_argument('input',type=Path)
            p.add_argument('--usb',choices=('connected','disconnected','active'),
                           help='operator-supplied USB condition for the last trace')
        else:
            p.add_argument('--mlv',type=Path)
            p.add_argument('--pause',action='append',default=[],metavar='FRAME:MS',
                           help='additional scenario with cumulative service delays')
            p.add_argument('--mbps',type=float,default=80)
            if command=='pipeline':
                p.add_argument('--service-log',type=Path,help='derive write penalties from a matching clip log')
                p.add_argument('--capture-us',type=int,default=0)
                p.add_argument('--spike-us',action='append',default=[],metavar='FRAME:US')
                layout=p.add_mutually_exclusive_group()
                layout.add_argument('--segments',type=int,nargs='+',help='custom output areas in MiB')
                layout.add_argument('--grants',type=int,default=4,help='model recorder SRM layout')
                p.add_argument('--reserve-audio',action='store_true',help='reserve PCM space only')
                p.add_argument('--unaligned',action='store_true',help='unaligned SRM bases')
                p.add_argument('--expanded-ring',action='store_true',help='simulate the larger input ring with custom usable output segments')
                p.add_argument('--encoder-us',type=int,nargs='+',default=[30000,40000,45000])
                p.add_argument('--call-us',type=int,default=0)
            else:
                p.add_argument('--mib',type=int,default=160)
    p=sub.add_parser('service',help='reconstruct a complete video-only write history')
    p.add_argument('mlv',type=Path)
    p.add_argument('log',type=Path)
    p.add_argument('--fps',type=float,default=25)
    p=sub.add_parser('integrity')
    p.add_argument('clips',nargs='+',type=Path)
    p.add_argument('--fps',type=float,default=25)
    p.add_argument('--fail',action='store_true')
    p=sub.add_parser('compare')
    p.add_argument('--factor',choices=('usb','modules','mode','sound','verify','prewrite','meter','batch','remaining','settings_log','pressure','table_advice'))
    p.add_argument('before',type=Path)
    p.add_argument('after',type=Path)
    p.add_argument('--tolerance',type=float,default=10)
    p.add_argument('--fail',action='store_true')
    p = sub.add_parser('record',help='record 13 s per take with existing Canon 14-bit settings')
    p.add_argument('output',type=Path)
    p.add_argument('--takes',type=int,choices=range(1,6),default=1)
    args = ap.parse_args()
    if args.cmd=='compare':
        if not 0<=args.tolerance<1e6:
            ap.error('invalid tolerance')
        result=compare(json.loads(args.before.read_text()),json.loads(args.after.read_text()),args.tolerance,args.factor)
        print(json.dumps(result,indent=2))
        if args.fail and (result['increases'] or result['failures']):
            raise SystemExit(1)
        return
    if args.cmd=='record':
        return campaign(args.output,args.takes)
    if not 0<args.fps<=1000:
        ap.error('invalid fps')
    if args.cmd=='service':
        try:
            result=service(args.mlv,args.log.read_text(errors='replace'),args.fps)
        except ValueError as exc:
            ap.error(str(exc))
        print(json.dumps(result,indent=2))
        return
    if args.cmd=='integrity':
        result=integrity(args.clips,args.fps)
        print(json.dumps(result,indent=2))
        if args.fail and any(result[k] for k in ('bad_markers','number_errors','time_errors','cadence_gaps')):
            raise SystemExit(1)
        return
    if args.cmd=='report':
        result = analyze(args.input.read_text(errors='replace'),args.fps)
        if args.usb:
            result['profiles'][-1]['settings']['usb']=args.usb
    else:
        pauses=defaultdict(int)
        for item in args.pause:
            if not re.fullmatch(r'[0-9]+:[0-9]+',item):
                ap.error('expected FRAME:MS')
            at,delay=map(int,item.split(':'))
            pauses[at]+=delay
        if args.cmd=='pipeline':
            sizes=([n for n,_,_,_ in blocks(args.mlv,jpeg_sizes=True)] if args.mlv
                   else [3000000]*1500)
            spikes=defaultdict(int)
            for item in args.spike_us:
                if not re.fullmatch(r'[0-9]+:[0-9]+',item):
                    ap.error('expected FRAME:US')
                at,delay=map(int,item.split(':'))
                spikes[at]+=delay
            try:
                history=None
                if args.service_log:
                    if not args.mlv or pauses:
                        ap.error('--service-log needs --mlv and excludes --pause')
                    history=service(args.mlv,args.service_log.read_text(errors='replace'),args.fps)
                if args.segments and (args.reserve_audio or args.unaligned):
                    ap.error('custom segments already specify usable capacity')
                if args.expanded_ring and not args.segments:
                    ap.error('--expanded-ring requires --segments including the loan and deducting input slots')
                layout=None if args.segments else recorder_segments(args.grants,args.reserve_audio,args.unaligned)
                result=pipeline(sizes,args.fps,args.mbps,args.segments,args.encoder_us,
                                args.call_us,pauses,spikes,args.capture_us,history,segment_bytes=layout,expanded=args.expanded_ring)
            except ValueError as exc:
                ap.error(str(exc))
            print(json.dumps(result,indent=2))
            return
        if not 0<args.mbps<1e6 or args.mib<=0:
            ap.error('invalid speed or capacity')
        if args.mlv:
            sizes,ticks = movie(args.mlv)
        else:
            sizes,ticks = [3000000]*1500,[]
        result = replay(sizes,args.fps,args.mbps,args.mib)
        if pauses:
            if max(pauses)>=len(sizes):
                ap.error('pause beyond end of clip')
            result['pauses_ms']=pauses
            result['combined']=simulate(sizes,args.fps,args.mbps,args.mib<<20,0,extra=pauses)
        if ticks:
            result['recorded_interval_us'] = stats((b-a for a,b in zip(ticks,ticks[1:])),1e6/args.fps)
    print(json.dumps(result,indent=2))


if __name__=='__main__':
    main()
