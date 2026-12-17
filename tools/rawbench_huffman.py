"""Offline predictor-1 training and chronological validation. No camera interface."""
from pathlib import Path
import argparse
import ctypes as c
import heapq
import json
import os
import struct
import subprocess
import tempfile
import rawbench


def lengths(hist):
    """All 15 categories and a dummy leaf to reserve the all-ones code."""
    if len(hist)!=15 or min(hist)<0:
        raise ValueError('expected 15 unsigned frequencies')
    queue=[(n+1,[i]) for i,n in enumerate(hist)]+[(0,[15])]
    heapq.heapify(queue)
    result=[0]*16
    while len(queue)>1:
        a,x=heapq.heappop(queue)
        b,y=heapq.heappop(queue)
        for i in x+y:
            result[i]+=1
        heapq.heappush(queue,(a+b,x+y))
    return result[:15]


def evaluate(rows,bits):
    if len(rows)<2 or bits not in (12,14):
        raise ValueError('need at least two frames and 12 or 14 bits')
    split=len(rows)//2
    train=rows[:split]
    test=rows[split:]
    table=lengths([sum(r[k] for r in train) for k in range(15)])
    stock=1 if bits==14 else 2
    # The real prime precedes the take. Use the last training frame as proxy.
    choice=train[-1][15]
    costs=dict(canon=sum(r[18] for r in test), alternative=sum(r[19] for r in test),
               trained=sum(sum(n*(i+table[i]) for i,n in enumerate(r[:15])) for r in test))
    costs['selected']=costs['canon' if choice==stock else 'alternative']
    return dict(bits=bits, training_frames=split, validation_frames=len(test),
                chosen_format=choice, category_code_lengths=table,
                scan_only_MBps_25p={k:round(v*25/len(test)/8e6,4) for k,v in costs.items()},
                alternate_votes=sum(r[15]!=stock for r in test),
                full_frame_alternate_votes=sum(r[19]*100<r[18]*97 for r in test),
                margin_disagreements=sum((r[15]!=stock)!=(r[19]*100<r[18]*97) for r in test),
                sample_disagreements=sum((r[15]!=stock)!=(r[19]<r[18]) for r in test))


def analyze(movie, bits):
    with movie.open('rb') as f:
        header=f.read(52+180)
    if (len(header)!=232 or struct.unpack_from('<4sI',header)!=(b'MLVI',52) or
        struct.unpack_from('<4sI',header,52)!=(b'RAWI',180) or
        struct.unpack_from('<HHI',header,24)!=(0,1,0) or
        struct.unpack_from('<H',header,32)[0]!=33):
        raise ValueError('expected a single finalized 5D4 LJ92 clip')
    levels=struct.unpack_from('<iii',header,52+44)
    input_bits={(14,2048,16383):14,(14,512,4095):12}.get(levels)
    if not input_bits or bits not in (12,14) or input_bits<bits:
        raise ValueError('unsupported RAWI levels or requested precision')
    width,height=struct.unpack_from('<HH',header,52+16)
    if struct.unpack_from('<4i',header,52+28)!=(height,width,width*14//8,width*height*14//8):
        raise ValueError('inconsistent RAWI dimensions or pitch')
    with tempfile.TemporaryDirectory() as tmp:
        lib=Path(tmp)/'measure.so'
        subprocess.run([os.environ.get('CC','cc'),'-std=c11','-O3','-Wall','-Wextra','-Werror',
                        '-Wno-unused-function','-fPIC','-shared',str(Path(__file__).with_suffix('.c')),
                        '-o',lib],check=True)
        measure=c.CDLL(str(lib)).measure
        measure.argtypes=[c.c_char_p,c.c_uint,c.c_uint,c.c_uint,c.c_uint,c.c_uint,c.POINTER(c.c_uint)]
        out=(c.c_uint*20)()
        rows=[]
        for _,_,num,data in rawbench.blocks(movie,True):
            if not measure(data,len(data),width,height,bits,input_bits,out) or sum(out[:15])!=width*height:
                raise ValueError(f'failed to decode frame {num}')
            rows.append(list(out))
        if len(rows)!=struct.unpack_from('<I',header,36)[0]:
            raise ValueError('frame count mismatch')
        return dict(evaluate(rows,bits),input_bits=input_bits)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('movie',type=Path)
    parser.add_argument('--bits',type=int,choices=(12,14),default=14)
    args=parser.parse_args()
    print(json.dumps(analyze(args.movie,args.bits),indent=2))
