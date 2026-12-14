"""Validate a storm BST1 file and export timing-preserving MLV using ML's 5D4 tools."""
from pathlib import Path
from tempfile import TemporaryDirectory
import argparse
import hashlib
import importlib
import json
import struct
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
stream=importlib.import_module('5d4_stream')


def convert(path,output):
    with path.open('rb') as f, TemporaryDirectory() as tmp:
        head=f.read(512)
        if len(head)!=512:
            raise ValueError('Truncated header')
        words=struct.unpack('<128I',head)
        _,w,h,pitch,n,mark=words[:6]
        if (head[:4]!=b'BST1' or (w,h,pitch)!=(1824,774,3648)
                or not 2<=n<=6 or mark+2!=n or path.stat().st_size!=512+n*stream.SIZE):
            raise ValueError('Invalid layout or partial burst')
        raw=Path(tmp)/'capture.raw'
        stamp=0
        with raw.open('xb') as data, stream.index_path(raw).open('x') as index:
            print(json.dumps(stream.FORMAT),file=index)
            for i in range(n):
                tick,cost,base=words[8+i*3:11+i*3]
                delta=(tick-prev)&0xffffffff if i else 0
                if (i and (not 18000<=delta<=90000 or base==last)) or cost>=35000 or base not in (0x06201988,0x3866f648):
                    raise ValueError('Frame sequence or timing invalid')
                prev,last=tick,base
                stamp+=delta
                if i==mark:
                    trigger_us=stamp
                b=f.read(stream.SIZE)
                data.write(b)
                print(json.dumps(dict(sequence=i+1, timestamp_us=stamp,delta_us=delta,
                      copy_us=cost, estimated_skips=max(0,(delta+20000)//40000-1),
                      sha256=hashlib.sha256(b).hexdigest())),file=index)
        return dict(stream.export_mlv(raw,output),trigger_index=mark,trigger_us=trigger_us)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path)
    parser.add_argument('output',type=Path)
    a=parser.parse_args()
    print(json.dumps(convert(a.source,a.output)))
