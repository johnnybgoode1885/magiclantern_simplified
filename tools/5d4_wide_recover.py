"""Recover complete WJB1 or WJS1 frame pairs from unordered chunks into a new directory."""
import argparse
import functools
import hashlib
import re
from dataclasses import dataclass
import json
import mmap
from pathlib import Path
import struct
import subprocess
import zlib

@dataclass(frozen=True)
class Band:
    path: Path
    offset: int
    size: int
    crc: int
    tick: int
    width: int
    height: int
    factor: int
    cfa: int
    scan_only: bool

@functools.lru_cache(maxsize=2)
def huffman(decoder):
    data=subprocess.check_output([str(decoder),'--huffman'])
    if hashlib.sha256(data).hexdigest()!='532fd667aa5541439e4fc89f189259b1b137993ca5dfcbb6970ab411aee79cdf':
        raise ValueError('unexpected Huffman tables')
    return data

def rebuild(payload,w,rows,tables,decoder):
    """Only the observed three-component baseline 422 syntax without restarts."""
    if len(tables)!=128 or not all(tables) or not payload or re.search(rb'\xff(?!\x00)',payload):
        raise ValueError('unexpected JPEG markers or quantization')
    return (bytes.fromhex('ffd8 ffdb0084 00')+tables[:64]+b'\x01'+tables[64:]
            +bytes.fromhex('ffc00011 08')+struct.pack('>HH',rows,w)
            +bytes.fromhex('03 012100 021101 031101 ffc401a2')+huffman(decoder)
            +bytes.fromhex('ffda000c 03010002110311003f00')+payload+b'\xff\xd9')

def quantization(factor):
    # JPEG Annex K.2 chroma, 19 percent, zigzag order
    chroma = [17, 18, 18, 24, 21, 24, 47, 26, 26, 47, 99, 66, 56, 66] + [99]*50
    base = bytes((v*19+50)//100 for v in chroma)
    return bytes([1])*64+bytes(v*factor for v in base)


def scan(path, issues, chunks):
    with path.open('rb') as f:
        size=f.seek(0,2)
        if not size:
            issues.append([str(path),0,'empty'])
            return
        with mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as data:
            last=0
            owner=None
            if size>=4096 and data[:4]==b'WJF1':
                _,ordinal,identity,crc=struct.unpack_from('<4sIQI',data)
                if identity and crc==zlib.crc32(data[:16]):
                    owner=identity
                    seen=chunks.setdefault(owner,set())
                    if ordinal in seen:
                        issues.append([str(path),ordinal,'duplicate chunk'])
                    seen.add(ordinal)
                    last=4096
                else:
                    issues.append([str(path),0,'header'])
            for end in range(4096,size+1,4096):
                pos=end-64
                tag=data[pos:pos+4]
                if tag not in (b'WJB1',b'WJS1'):
                    continue
                _,length,clip,seq,tick,w,h,q,cfa,n,total,crc,fps,check=struct.unpack_from('<4sIQIQ9I',data,pos)
                start=end-total
                if (length!=64 or not clip or fps!=25 or not 1<=q<=4 or cfa>4 or
                    not 16<=w<=8192 or w%16 or not 16<=h<=8192 or h%8 or
                    not 4<=n<=0x1000000 or total!=((n+4095)//4096+1)*4096 or
                    start<last or zlib.crc32(data[pos:pos+60])!=check):
                    issues.append([str(path),pos,'footer'])
                    continue
                if owner is not None and clip!=owner:
                    issues.append([str(path),start,'foreign band'])
                    continue
                if ((tag==b'WJB1' and (data[start:start+2]!=b'\xff\xd8' or data[start+n-2:start+n]!=b'\xff\xd9'))
                    or zlib.crc32(data[start:start+n])!=crc):
                    issues.append([str(path),start,'payload'])
                    continue
                if start!=last:
                    issues.append([str(path),last,'skipped',start-last])
                last=end
                yield (clip,seq),Band(path,start,n,crc,tick,w,h,q,cfa,tag==b'WJS1')
            if last!=size:
                issues.append([str(path),last,'tail',size-last])

def render(band,side,decoder):
    with band.path.open('rb') as f:
        f.seek(band.offset)
        buf=f.read(band.size)
    if len(buf)!=band.size or zlib.crc32(buf)!=band.crc:
        raise ValueError('payload changed')
    top=band.height//16*8
    rows=band.height-top if side else top
    if band.scan_only:
        buf=rebuild(buf,band.width,rows,quantization(band.factor),decoder)
    cmd=[str(decoder),str(band.width),str(rows),str(len(buf)),str(band.factor)]
    raw=subprocess.run(cmd,input=buf,stdout=subprocess.PIPE,check=True).stdout
    if len(raw)!=2*rows*band.width:
        raise ValueError('wrong output size')
    return raw

def recover(paths,dest,decoder):
    issues=[]
    bands={}
    chunks={}
    for path in paths:
        for key,band in scan(path,issues,chunks):
            if key in bands:
                issues.append([*key,'duplicate'])
                bands[key]=None
            else:
                bands[key]=band
    for identity,ordinals in chunks.items():
        expected=0
        for ordinal in sorted(ordinals):
            if ordinal!=expected:
                issues.append([identity,expected,'missing chunks through',ordinal-1])
            expected=ordinal+1
    dest.mkdir()
    frames=[]
    previous={}
    for clip,index in sorted({(clip,seq//2) for clip,seq in bands}):
        a,b=(bands.get((clip,index*2+i)) for i in range(2))
        if not a or not b:
            issues.append([clip,index,'missing or ambiguous band'])
            continue
        if (a.tick,a.width,a.height,a.factor,a.cfa)!=(b.tick,b.width,b.height,b.factor,b.cfa):
            issues.append([clip,index,'pair mismatch'])
            continue
        try:
            top=render(a,0,decoder)
            bottom=render(b,1,decoder)
        except (subprocess.CalledProcessError,ValueError):
            issues.append([clip,index,'decode'])
            continue
        if index!=previous.get(clip,-1)+1:
            issues.append([clip,previous.get(clip,-1)+1,'gap until',index])
        previous[clip]=index
        name=f'{clip:016x}-{index:010d}.u16le'
        with (dest/name).open('xb') as f:
            f.write(top)
            f.write(bottom)
        frames.append(dict(file=name,clip=f'{clip:016x}',frame=index,tick_us=a.tick,
                           width=a.width,height=a.height,fps=25,factor=a.factor,
                           cfa=['unknown','RGGB','GRBG','GBRG','BGGR'][a.cfa]))
    with (dest/'report.json').open('x') as f:
        json.dump(dict(frames=frames,issues=issues),f,indent=2)
    return len(frames),len(issues)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--decoder',required=True,type=Path)
    p.add_argument('--out',required=True,type=Path)
    p.add_argument('chunks',nargs='+',type=Path)
    args=p.parse_args()
    good,bad=recover(args.chunks,args.out,args.decoder.resolve(strict=True))
    print(f'{good} frames, {bad} issues')
    raise SystemExit(2 if not good else int(bool(bad)))
