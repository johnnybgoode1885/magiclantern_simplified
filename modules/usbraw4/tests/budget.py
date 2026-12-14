"""Offline M2 capture/encode budget. Pass the fixture directory."""
from pathlib import Path
import csv
import json
import re
import subprocess
import sys
from collections import defaultdict
from statistics import median

base = Path(__file__).resolve().parents[1]
logs = Path(sys.argv[1])/'usb-logs'
data = json.loads((logs/'srm-grant-recording-first-run/summary.json').read_text())


def records(name):
    with (logs/'latest'/name).open() as fp:
        for row in csv.DictReader(fp):
            yield {k:int(v,0) for k,v in row.items() if v and k}


trace = {r['write_count']:r for r in records('RAWTRACE.CSV') if r['fingerprint_valid']}
assert len(trace)>40
clock_mask = (1<<20)-1
width,height = 4248,2214
pitch = width*14//8
groups = defaultdict(list)
points = []
for r in records('RAWEDMAC.CSV'):
    if r['state']!=8:
        continue
    count = r['write_count']
    frame = trace[count]
    addr = r['shadow_address']
    off = r['live_address']-addr
    assert 0<off<pitch*height and frame['edmac8_shadow_addr']==addr
    elapsed = (r['tick']-frame['write_tick']) & clock_mask
    assert elapsed<41000
    groups[count].append((elapsed,off))
    points.append(f"{count} {addr:x} {pitch*(height-1)} {r['live_address']:x}")

changes,stale = [],0
for i,f in trace.items():
    assert f['edmac8_shadow_10']==((height-2)<<16)|pitch
    if i-1 not in trace:
        continue
    if f['raw_fingerprint']!=trace[i-1]['raw_fingerprint']:
        changes.append(i)
    elif f['completion_edmac8']==f['edmac8_shadow_addr']+pitch*(height-1):
        stale+=1
dt = [(trace[j]['write_tick']-trace[i]['write_tick']) & clock_mask
      for i,j in zip(changes,changes[1:])]
assert all(79000<t<81000 for t in dt) and stale
print('Stock 4K changes',len(changes),'interval us',min(dt),max(dt),
      'repeated fingerprint at adjusted endpoint',stale)
rates = []
for i,window in groups.items():
    assert i+1 in changes
    # Regression on movement only. A sampled endpoint does not prove last row.
    midx = sum(x for x,y in window)/len(window)
    midy = sum(y for x,y in window)/len(window)
    rate = sum((x-midx)*(y-midy) for x,y in window)/sum((x-midx)**2 for x,y in window)
    rates.append(rate)
assert abs(median(rates) - (2*pitch*50/1444))<.1
print('Measured stock active MB/s',round(min(rates),2),round(max(rates),2))
full = 5680*2670*14//8
print('Modeled full raster',full,'bytes, minimum continuous MB/s',full/40000,
      'required active MB/s if 1335 TG pairs at 1444 clocks',round(full/(1335*1444/50),3))
print('At observed stock slope, modeled transfer us',round(full/median(rates)),
      'target TG active us',1335*1444/50,'nominal blanking us',40000-1335*1444/50)
# Deduplicate cumulative card logs. Keep source and reject conflicting timings.
takes = {}
for p in sorted(logs.glob('*/RAW4K.LOG')):
    for line in p.read_text(errors='replace').splitlines():
        if 'FHD-LJ92 ' not in line or 'cbr_avg_us=' not in line:
            continue
        metadata = dict(re.findall(r'(\w+)=(\d+)',line))
        if int(metadata['encoded'])<10:
            continue
        clip,_,size = line.split()[:3]
        fields = tuple(int(metadata[k]) for k in
                       ('encoded','cbr_avg_us','unpack_avg_us','enc_avg_us','retries'))
        assert takes.setdefault(clip,(size,fields))==(size,fields)
print('Distinct timed takes',len(takes))
costs = [40000]
for size in sorted(set(s for s,f in takes.values())):
    times = [(f[1],clip,f) for clip,(s,f) in takes.items() if s==size]
    fastest,clip,fields = min(times)
    w,h = map(int,size.split('x'))
    projected = round(fastest*4960*2616/(w*h))
    print(size,len(times),'fastest mean callback us',fastest,clip,
          'median of means',median(t[0] for t in times),
          'projected linear us',projected)
    if size=='2232x1261':
        costs += [fastest*2,projected]
assert len(costs)==3
payload = '\n'.join(map(str,costs+[0]))+'\n'+'\n'.join(points)+'\n'
binary = base/'build/ownership14'
binary.parent.mkdir(exist_ok=True)
subprocess.run(['gcc','-I',base,'-Wall','-Wextra','-Werror','-O2',
                '-fsanitize=undefined','-fsanitize-undefined-trap-on-error',
                base/'tests/ownership14.c','-o',binary],check=True)
for phase, result in data.items():
    assert result['fifo_h']==4248
    grants = result['grants']
    assert all(g['released'] for g in grants)
    spec = str(len(grants))+'\n'+''.join(f"{g['base']} {g['size']}\n" for g in grants)
    print('Replay of',phase,'grant list',flush=True)
    subprocess.run([binary],input=spec+payload,text=True,check=True)
