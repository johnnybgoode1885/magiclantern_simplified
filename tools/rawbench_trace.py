"""Offline 5D4 replay. Measured accounting and counterfactual simulation are separate."""
from collections import deque
from dataclasses import dataclass, replace
from statistics import median
from pathlib import Path
from math import ceil, isfinite
import re
import struct
import hashlib
import rawbench as rb

PERIOD = 40000
SRC = Path(__file__).resolve().parents[1] / 'modules/raw_video/mlv_lite'
HEADER = (SRC / 'fhd_lj.h').read_text() + '\n' + (SRC / 'lj_shoot.h').read_text()


def limit(name):
    return int(re.search(r'^#define LJ_' + name + r' (0x[\da-fA-F]+|\d+)', HEADER, re.M)[1], 0)


MAXIMUM, ALIGN, RING, QUEUE, RUN, GUARD = map(limit, (
    'OUTMAX', 'ALIGN', 'RING_MAX', 'QMAX', 'RUN_MAX', 'KG_BEFORE'))


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


@dataclass(frozen=True)
class Frame:
    at: int
    capture: int
    size: int
    encode: int
    ready: int
    callback: int
    failed: bool = False
    inferred: bool = False


@dataclass
class Trace:
    frames: list
    grants: list
    writes: list
    gaps: list
    measured: dict

    @property
    def us_per_byte(self):
        return median(w['duration']/w['bytes'] for w in self.writes)


def load(movie, log):
    """Only accept a complete, single-piece disk take. RPC IDs include failed encodes."""
    sessions = re.split(r'(?m)^(?=\S+ FHD-LJ92 )', log.read_text(errors='replace'))
    matches = [s for s in sessions if s.split() and
               Path(s.split()[0]).name.upper() == movie.name.upper()]
    require(len(matches) == 1, 'need exactly one session matching the MLV filename')
    text = matches[0]
    report = rb.analyze(text)
    require(len(report['sessions']) == len(report['profiles']) == 1, 'expected one RP1 trace')
    p, summary = report['profiles'][0], report['sessions'][0]
    require(all(k in summary for k in ('captured','saved','encoded','failed','overruns','write_fail')),
            'incomplete session counters')
    cfg = p.get('settings', {})
    require(p.get('mode') == 'record' and not cfg.get('pre') and not any(p['dropped_samples'].values()),
            'need a full, non-PRE recording profile')
    require(cfg.get('ring') in (limit('RING_BASE'), RING) and cfg.get('areas') and 'pool_bytes' in p, 'unknown memory layout')
    require(cfg.get('batch',2*RUN) in (1,2,4,6,2*RUN), 'invalid profile batch limit')
    # A shoot suite can contain unequal chunks. Keep every physical
    # boundary so replay cannot place a DMA window across two leases.
    recorded = [line.split()[1:] for line in text.splitlines() if line.startswith('RPAREAS ')]
    require(len(recorded) <= 1 and all(recorded), 'invalid area list')
    count = int(recorded[0][0]) if recorded else cfg['areas']
    expanded = cfg['ring'] == RING
    require(not expanded or recorded, 'expanded ring requires a shooting loan')
    layouts = [rb.recorder_segments(count, cfg['sound'], u, legacy=old, expanded=expanded)
               for old in ((False,) if expanded else (False, True)) for u in (False, True)]
    if recorded:
        grants = list(map(int, recorded[0][1:]))
        extra = grants[count:]
        require(count == 4 and len(grants) == cfg['areas'] and grants[:count] in layouts
                and 0 < len(extra) <= limit('SHOOT_CHUNKS')
                and (not expanded or sum(extra) >= 192 << 20)
                and sum(extra) <= limit('SHOOT_MAX_MIB') << 20
                and all(n >= MAXIMUM + ALIGN and n % ALIGN == 0 for n in extra),
                'invalid shooting memory layout')
    else:
        grants = next((g for g in layouts if sum(g) == p['pool_bytes']), None)
    require(grants and sum(grants) == p['pool_bytes'], 'profile pool does not match recorder grants')
    def rows(tag):
        return [dict(zip(rb.FIELDS[tag], map(int, line.split()[1:])))
                for line in text.splitlines() if line.startswith(tag + ' ')]
    cap, enc, writes = map(rows, rb.FIELDS)
    blocks = list(rb.blocks(movie))
    require(all(w['duration']>0 and w['ok']==1 for w in writes), 'invalid service samples')
    require(cap and enc and writes and len(cap) == summary['captured'] and
            len(blocks) == len(enc) == summary['saved'] == summary['encoded'] and
            not summary['write_fail'], 'missing or failed writes')
    require(all(c['frame'] == i and c['ok']==1 for i,c in enumerate(cap)), 'incomplete capture history')
    require(enc[0]['frame'] == 0 and enc[-1]['frame'] == len(cap)-1, 'unbounded encoder failures')
    previous = -1
    last_end = 0
    for (size,tick,num,_), e in zip(blocks,enc):
        require(previous < num < len(cap) and e['frame'] == num and
                tick == cap[num]['at'] - cap[0]['at'], 'capture ID or time mismatch')
        require(0 < e['bytes'] <= MAXIMUM and e['alloc'] < e['total'] and
                max(last_end,cap[num]['at']+cap[num]['kick']) <= e['at'] and e['attempts'] and
                e['engine'] <= e['total'], 'invalid encode')
        last_end=e['at']+e['total']
        previous = num
    with movie.open('rb') as f:
        header = f.read(52)
        require(len(header) == 52 and header[:4] == b'MLVI' and
                struct.unpack_from('<HHI',header,24) == (0,1,0) and
                struct.unpack_from('<I',header,36)[0] == len(enc) and
                struct.unpack_from('<II',header,44) == (25000,1000), 'need one finalized 25p piece')
    for (payload,_,_,_),e in zip(rb.blocks(movie,jpeg_sizes=True),enc):
        require(payload == (e['bytes']+3)&~3, 'JPEG length mismatch')
    i = 0
    end = 0
    gaps = []
    for w in writes:
        stop = i+w['frames']
        require(i < stop <= len(enc) and w['frame']==enc[i]['frame'] and
                w['bytes']==sum(b[0] for b in blocks[i:stop]) and w['at']>=end and
                w['at']>=enc[stop-1]['at']+enc[stop-1]['total'], 'batch boundary or timing mismatch')
        gaps.append(w['at']-max(end,enc[i]['at']+enc[i]['total']))
        end = w['at'] + w['duration']
        i = stop
    require(i == len(enc), 'unwritten frames')
    # Reconstruct occupancy independently of the model. Only whole write
    # completions retire records. RPE ends just before publication.
    events = [(e['at']+e['total'],1,b[0]) for e,b in zip(enc,blocks)]
    events += [(w['at']+w['duration'],-w['frames'],-w['bytes']) for w in writes]
    live = depth = peak = high = 0
    for _,n,b in sorted(events):
        depth += n
        live += b
        high = max(high,live)
        peak = max(peak,depth)
        require(min(live,depth)>=0 and live<=sum(grants) and depth<=QUEUE,'invalid occupancy')
    require(live == depth == 0, 'trace does not drain')
    frames = []
    by_id = {e['frame']: e for e in enc}
    for i,c in enumerate(cap):
        at = c['at']-cap[0]['at']
        capture = c['kick']+c['check']
        if i:
            steps = (at-frames[-1].at+PERIOD//2)//PERIOD
            require(1 <= steps <= 384, 'invalid capture gap')
            last = frames[-1]
            if last.failed:
                last=next(item for item in reversed(frames) if not item.failed)
            origin=frames[-1].at
            for k in range(1,steps):
                frames.append(Frame(origin+k*PERIOD, last.capture,last.size,last.encode,
                                    last.ready,last.callback,inferred=True))
        if i in by_id:
            e = by_id[i]
            cost=e['total']-e['alloc']
            # Only replace the phase wait. Preserve non-engine bookkeeping,
            # callbacks, Stop and complete retry costs in the launch sweep.
            phase=max(0,e['engine']-e['ready']-e['callback']) if e['attempts']==1 else 0
            frame = Frame(at,capture,e['bytes'],cost,e['ready'],max(1,cost-e['ready']-phase))
        else:
            # Failed jobs have no RPE. Partition the bounded interval
            # equally, never charge it to the next successful job as well.
            left = by_id[max(j for j in by_id if j<i)]
            right = by_id[min(j for j in by_id if j>i)]
            span = right['at']-left['at']-left['total']
            require(span>0,'missing failure interval')
            frame = Frame(at,capture,0,max(1,span//(right['frame']-left['frame']-1)),0,0,True)
        frames.append(frame)
    require(len(frames)-len(cap)==summary['overruns'] and len(cap)-len(enc)==summary['failed'],
            'slot losses do not reconcile with recorder counters')
    signature = hashlib.sha256(repr((cap,enc,writes,grants,blocks,sorted(cfg.items()))).encode()).hexdigest()
    measured = dict(trace_sha256=signature,captured=len(cap), saved=len(enc), slots=len(frames), inferred=len(frames)-len(cap),
                    failed=len(cap)-len(enc), peak_queue=peak, peak_bytes=high,
                    logged_peak_bytes=p['peak_occupied_bytes'], write_window=p['write_window'],
                    profile_settings=cfg, encoder_alloc_us=sum(e['alloc'] for e in enc),
                    drain_us=end-cap[-1]['at'], first_write_us=writes[0]['at'])
    return Trace(frames,grants,writes,gaps,measured)


@dataclass(frozen=True)
class Policy:
    allocator: str = 'fifo'
    batch: str = 'fixed'
    scheduler: str = 'observed'
    second_mbps: float = 0
    prepay_us: int = 0
    fault: tuple = ()   # lane, one-based call, short|timeout|disconnect
    phase_us: int = 0   # assumed delay from capture kick to next E
    overhead_us: int = 0
    max_batch: int = 2*RUN


def place(grants, cursor, live, strategy):
    """Per-grant coordinates. A reservation always covers the largest possible JPEG."""
    area, pos = cursor
    oldest = live[0] if live else None
    def fits(g,start,end):
        dma = (start+32+ALIGN-1)&-ALIGN
        if dma+MAXIMUM <= end:
            return g,start,dma
    if strategy == 'reset' and not live:
        area = max(range(len(grants)),key=grants.__getitem__)
        pos = 0
    if strategy in ('fifo','reset'):
        for _ in range(len(grants)+1):
            stop = oldest and oldest.area==area and oldest.start>=pos
            found = fits(area,pos,oldest.start if stop else grants[area])
            if found or stop:
                return found
            area,pos = (area+1)%len(grants),0
        return None
    # Keep contiguous spans when possible. Otherwise compare free extents
    # bounded by every live record, including both writers' pinned batches.
    candidates = []
    for g,end in enumerate(grants):
        start = 0
        for lo,hi in sorted((r.start,r.end) for r in live if r.area==g) + [(end,end)]:
            found = fits(g,start,lo)
            if found:
                if (g,start)==cursor:
                    return found
                candidates.append((lo-found[2],found))
            start = hi
    if candidates:
        return (min if strategy=='tight' else max)(candidates)[1]


@dataclass
class Record:
    slot: int
    area: int
    start: int
    end: int
    lane: int = -1
    complete: bool = False


class Card:
    def __init__(self, lane, trace, policy):
        self.lane, self.trace, self.policy = lane, trace, policy
        self.calls = self.bytes = self.until = 0
        self.pending = []
        self.fault = None

    def issue(self, now, batch):
        self.calls += 1
        self.pending = batch
        size = sum(r.end-r.start for r in batch)
        if self.lane:
            duration = ceil(size/self.policy.second_mbps)+self.policy.overhead_us
        else:
            # Keep each observed service sample tied to its position in
            # the byte stream. Each queued gap and stall is charged once.
            duration = self.policy.overhead_us
            first = self.bytes
            for i,w in enumerate(self.trace.writes):
                n = w['bytes']
                if first < n and size:
                    part = min(n-first,size)
                    spike = w['penalty']
                    if first == 0:
                        duration += self.trace.gaps[i] + spike - w.get('prepaid',0)
                    duration += ceil((w['duration']-spike)*part/n)
                    size -= part
                    first = 0
                    if not size:
                        break
                else:
                    first -= n
            if size:
                duration += ceil(size*self.trace.us_per_byte)
        for r in batch:
            r.lane = self.lane
        fault = self.policy.fault
        if fault and (self.lane,self.calls)==fault[:2]:
            self.fault = fault[2]
            if self.fault=='timeout':
                duration += 1000000
        self.until = now+max(1,duration)


def encode_time(f, now, policy):
    if f.failed or f.ready+f.callback >= f.encode or policy.scheduler == 'observed':
        return f.encode
    # Synthetic E grid for sensitivity testing. No E timestamps in RPC.
    # Only readiness can overlap a preceding job in the speculative model.
    # One shared engine. Never overlap two launches or trim callback time.
    ready = now + f.ready
    if policy.scheduler == 'prefetch':
        ready = max(now, f.at+f.capture+f.ready)
    phase = (ready-policy.phase_us)%PERIOD
    if phase < 2000:
        ready += 2000-phase
    elif phase > 10000:
        ready += PERIOD+2000-phase
    if ready%PERIOD < GUARD:
        ready += GUARD-ready%PERIOD
        phase = (ready-policy.phase_us)%PERIOD
        if not 2000<=phase<=10000:
            ready += (2000-phase)%PERIOD
    require(2000 <= (ready-policy.phase_us)%PERIOD <= 10000 and ready%PERIOD>=GUARD,
            'synthetic launch conflicts with kick guard')
    return ready-now+f.callback


def simulate(source, policy=Policy(), *, manifest=False):
    ring = source.measured.get('profile_settings',{}).get('ring',limit('RING_BASE'))
    require(policy.allocator in ('fifo','reset','tight','wide') and
            policy.scheduler in ('observed','window','prefetch') and
            policy.batch in ('fixed','adaptive','pressure','one','two','four','dual_limited') and
            1<=policy.max_batch<=2*RUN and 0<=policy.phase_us<PERIOD and isfinite(policy.second_mbps) and
            0<=policy.second_mbps<=10000 and policy.prepay_us>=0 and policy.overhead_us>=0,
            'invalid policy')
    require(policy.batch!='dual_limited' or policy.second_mbps>0, 'limited lane requires a second card')
    if policy.fault:
        lane,call,kind=policy.fault
        require(0<=lane<=int(bool(policy.second_mbps)) and call>0 and
                kind in ('timeout','disconnect','short'), 'invalid card fault')
    trace = replace(source,writes=[w.copy() for w in source.writes])
    rate = trace.us_per_byte
    for w in trace.writes:
        w['penalty'] = max(0,w['duration']-ceil(w['bytes']*rate)) if w['duration']>=250000 else 0
    slowest = max(trace.writes,key=lambda w:w['penalty'])
    prepaid = slowest['prepaid'] = min(policy.prepay_us,slowest['penalty'])
    cards = [Card(0,trace,policy)]
    if policy.second_mbps:
        cards.append(Card(1,trace,policy))
    live, inputs = deque(),deque()
    cursor = (0,0)
    now = index = dropped = failed = peak = occupancy = blocked = 0
    encoding = blocked_since = first_drop = fault = None
    committed = []
    warning = None
    service_history = deque(maxlen=16)
    frames = trace.frames
    while index<len(frames) or inputs or live:
        events = [c.until for c in cards if c.pending]
        if index<len(frames):
            events.append(frames[index].at)
        if encoding:
            events.append(encoding[0])
        elif inputs:
            f=frames[inputs[0]]
            if f.at+f.capture>now:
                events.append(f.at+f.capture)
        require(events,'pipeline deadlock or unusable grant')
        now = min(events)
        for c in cards:
            if c.pending and c.until==now:
                if c.fault:
                    fault = c.fault
                    break
                service_history.append((now-c.started,len(c.pending)))
                for r in c.pending:
                    r.complete=True
                    c.bytes+=r.end-r.start
                c.pending=[]
        while live and live[0].complete:
            r = live.popleft()
            committed.append((r.slot,r.lane,r.end-r.start))
        if fault:
            break  # no reuse of failed or outstanding DMA spans
        if encoding and encoding[0]==now:
            _,g,start,dma=encoding
            slot=inputs.popleft()
            f=frames[slot]
            if f.failed:
                failed+=1
            else:
                require(0<f.size<=MAXIMUM,'invalid JPEG size')
                end=(dma+f.size+3)&~3
                live.append(Record(slot,g,start,end))
                cursor=(g,end)
                peak=max(peak,len(live))
                occupancy=max(occupancy,sum(r.end-r.start for r in live))
            encoding=None
        if index<len(frames) and frames[index].at==now:
            if len(inputs)==ring:
                if not dropped:
                    first_drop=index
                dropped+=1
            else:
                inputs.append(index)
            index+=1
        if inputs and not encoding:
            f=frames[inputs[0]]
            if f.at+f.capture<=now:
                room=place(trace.grants,cursor,live,policy.allocator) if len(live)<QUEUE else None
                if room:
                    g,start,dma=room
                    require(dma%ALIGN==0 and start+32<=dma and dma+MAXIMUM<=trace.grants[g] and
                            all(r.area!=g or start>=r.end or dma+MAXIMUM<=r.start for r in live),
                            'unsafe output reuse')
                    if blocked_since is not None:
                        blocked+=now-blocked_since
                        blocked_since=None
                    encoding=(now+encode_time(f,now,policy),g,start,dma)
                elif blocked_since is None:
                    blocked_since=now
        for card in cards:
            if card.pending:
                continue
            pending=[r for r in live if r.lane<0]
            if not pending:
                break
            depth=len(pending)
            cap={'one':1,'two':2,'four':4}.get(policy.batch,2*RUN)
            cap=min(cap,policy.max_batch)
            budget=16<<20
            if policy.batch in ('adaptive','pressure'):
                budget=(16 if depth>=10 else 12 if depth>=5 else 8)<<20
            if card.lane and policy.batch=='dual_limited':
                # Don't pin a large secondary batch behind a slow lane.
                # Allow a single frame even if it exceeds one ring of time.
                budget=min(budget,max(0,ring*PERIOD-policy.overhead_us)*policy.second_mbps)
            if policy.batch=='pressure':
                cap=min(cap,max(1,ring-len(inputs)))
            batch=[]
            for r in pending[:cap]:
                if batch and (batch[-1].area!=r.area or batch[-1].end!=r.start or
                              r.end-batch[0].start>budget):
                    break
                batch.append(r)
            card.started = now
            card.issue(now,batch)
        # Online estimate from past completions only. Approximate the time
        # to fill remaining bytes at the current mean JPEG size. Actual
        # reservations can run out earlier at a grant boundary.
        if warning is None and live and len(service_history)>=3 and len(cards)==1:
            occupied=sum(r.end-r.start for r in live)
            free=sum(trace.grants)-occupied
            size=occupied/len(live)
            throughput=sum(n for t,n in service_history)/sum(t for t,n in service_history)
            growth=1/PERIOD-throughput
            if growth>0 and (free/size + ring-len(inputs))/growth < 1000000:
                warning=now
    require(not policy.fault or fault,'fault target not reached')
    require(fault or len(committed)+failed+dropped==len(frames),'lost frame ownership')
    require(all(a[0]<b[0] for a,b in zip(committed,committed[1:])), 'reordered frame')
    result=dict(first_pressure_warning_us=warning,saved=len(committed), dropped=dropped, first_drop=first_drop, failed=failed,
                peak_queue=peak, peak_bytes=occupancy, blocked_us=blocked,
                finish_us=now+prepaid, prepay_us=prepaid, drain_us=now-frames[-1].at if not fault else None,
                fault=fault, complete=not fault, pinned_records=len(live),
                cards=[dict(calls=c.calls,bytes=c.bytes) for c in cards])
    if manifest:
        result['manifest']=committed
    return result


def sweep(trace, second_mbps=0):
    settings=trace.measured.get('profile_settings',{})
    recorded=Policy(batch='pressure' if settings.get('pressure') else 'fixed',
                    max_batch=settings.get('batch',2*RUN))
    policies = {'baseline':recorded,'fixed':Policy(),'reset':Policy(allocator='reset'),
                'tight':Policy(allocator='tight'),'wide':Policy(allocator='wide'),
                'prepay_upper_bound':Policy(prepay_us=10000000)}
    for batch in ('one','two','four','adaptive','pressure'):
        policies[batch]=Policy(batch=batch)
    for scheduler in ('window','prefetch'):
        for phase in (24000,26000,28000,30000):
            policies[f'{scheduler}_{phase}']=Policy(scheduler=scheduler,phase_us=phase)
    if second_mbps:
        policies['dual']=Policy(second_mbps=second_mbps)
        policies['dual_limited']=Policy(second_mbps=second_mbps,batch='dual_limited')
        policies['dual_pressure']=Policy(second_mbps=second_mbps,batch='pressure')
    # Sensitivity to extra per-call overhead beyond the recorded byte costs.
    for key in ('baseline','one','pressure'):
        policies[key+'_extra_ms']=replace(policies[key],overhead_us=1000)
    scenarios={key:simulate(trace,p) for key,p in policies.items()}
    # Replay the first handoff failure on each active lane. Retained records
    # include the failed batch and anything waiting behind it.
    faults={}
    for lane,card in enumerate(scenarios.get('dual',scenarios['baseline'])['cards']):
        if card['calls']:
            for kind in ('short','disconnect','timeout'):
                policy=replace(policies.get('dual',recorded),fault=(lane,1,kind))
                fault=simulate(trace,policy)
                require(not fault['complete'] and fault['pinned_records'], 'lost failed batch')
                faults[f'{lane}_{kind}']=fault
    return dict(measured=trace.measured,simulated=scenarios,faults=faults,
                baseline_saved_error=scenarios['baseline']['saved']-trace.measured['saved'],
                second_mbps=second_mbps)


def regressions(reference, current):
    require(reference['measured']['trace_sha256']==current['measured']['trace_sha256'] and
            reference['second_mbps']==current['second_mbps'],'unmatched traces or card assumptions')
    require(reference.get('simulated',{}).get('baseline'), 'missing reference baseline')
    problems=[]
    for name,base in reference['simulated'].items():
        row=current['simulated'].get(name)
        if (not row or not row['complete'] or row['saved']<base['saved'] or
                row['dropped']>base['dropped'] or row['failed']>base['failed'] or
                row['finish_us']*100>base['finish_us']*105 or
                row['blocked_us']>base['blocked_us']+PERIOD):
            problems.append(name)
    for name,base in reference['faults'].items():
        fault=current['faults'].get(name)
        if (not fault or fault['complete'] or fault['fault']!=base['fault'] or
                not fault['pinned_records'] or fault['saved']<base['saved']):
            problems.append(name)
    return problems


if __name__=='__main__':
    import argparse,json
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('movie',type=Path)
    ap.add_argument('log',type=Path)
    ap.add_argument('--second-mbps',type=float,default=0,help='assumed independent second card speed')
    ap.add_argument('--stripe-test',action='store_true',help='round-trip source in two temporary host files')
    ap.add_argument('--against',type=Path,help='gate losses, failures, finish time and blocking against a matching report')
    args=ap.parse_args()
    try:
        trace=load(args.movie,args.log)
        report=sweep(trace,args.second_mbps)
        if args.stripe_test:
            from rawbench_stripe import experiment
            require(args.second_mbps>0,'supply --second-mbps for stripe test')
            # Only actual VIDFs can be copied. Remove inferred slots for the I/O test.
            actual=replace(trace,frames=[f for f in trace.frames if not f.inferred])
            sim=simulate(actual,Policy(second_mbps=args.second_mbps),manifest=True)
            require(not sim['dropped'],'insufficient service to stripe all saved frames')
            lanes=[lane for _,lane,_ in sim['manifest']]
            report['host_roundtrip']=[experiment(args.movie,lanes,flag) for flag in (False,True)]
        if args.against:
            report['regressions']=regressions(json.loads(args.against.read_text()),report)
        print(json.dumps(report,indent=2))
        if report.get('regressions'):
            raise SystemExit(1)
    except (OSError,ValueError,KeyError,TypeError) as exc:
        ap.error(str(exc))
