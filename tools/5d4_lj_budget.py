#!/usr/bin/env python3
"""Compare 5D4 RAW4K.LOG LJ92 batch speed, stream demand and stall cost."""
import argparse
import json
from pathlib import Path
import re


def report(text):
    sessions=re.split(r'(?m)^(?=(?:[AB]:/|\(no file\)))',text)
    for block in sessions:
        if not block or ' FHD-LJ92 ' not in block.splitlines()[0]:
            continue
        fields=dict(re.findall(r'\b(need_MBps|alloc_wait_ms|overruns|saved|prewrite|first_queue_ms|write_fail|warmup blocks)=([0-9.]+)',block))
        batches=[]
        for row in block.splitlines():
            if row.startswith('LJBATCH '):
                _,start,end,_,us,size,wrote=row.split()
                if int(us)<=0 or int(size)<=0 or int(size)!=int(wrote) or int(end)<int(start):
                    raise ValueError('Incomplete or invalid write batch')
                batches.append((int(us),int(size)))
        if not batches or 'need_MBps' not in fields:
            continue
        speed=sum(b for _,b in batches)/sum(t for t,_ in batches)
        demand=float(fields['need_MBps'])
        slow=re.search(r'writes_slow[^:]*:([^\n]*)',block)
        delays=[int(d) for _,off,k,d in re.findall(r'(\d+),(\d+),(-?\d+),(\d+)',slow[1] if slow else '')
                if int(k)>0 and not (int(k)==16384 and int(off)<16384*int(fields.get('warmup blocks',0)))]
        yield dict(fields,clip=block.split()[0],batches=len(batches),
                   sampled_write_MBps=round(speed,3),sampled_margin_MBps=round(speed-demand,3),
                   worst_listed_video_ms=max(delays,default=None),
                   incoming_during_stall_MB=round(demand*max(delays)/1000,2) if delays else None)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('log',type=Path)
    args=p.parse_args()
    try:
        rows=list(report(args.log.read_text(errors='replace')))
        if not rows:
            p.error('No complete LJ92 batch traces with a demand estimate')
        print(json.dumps(rows,indent=2))
    except (OSError,ValueError) as exc:
        p.error(str(exc))
