#!/usr/bin/env python3
"""Single silent RAW DNG from the 5D4 USB Live View stream or one CH8 frame."""
import argparse
from importlib import import_module
from pathlib import Path
import struct

raw = import_module("5d4_stream")


def dng(data, black=4088, white=16383):
    """Little-endian uncompressed CFA DNG. Preserve the entire source plane."""
    if len(data)!=raw.SIZE or not 0 <= black < white <= 65535:
        raise ValueError('Expected 1824x774 RAW16 and ordered levels')
    fields = {}

    def tag(key,kind,*values):
        code = {1:'B',2:'s',3:'H',4:'I',5:'I',10:'i'}[kind]
        value = values[0] if kind==2 else struct.pack('<'+code*len(values),*values)
        count = len(value) if kind==2 else len(values)//(2 if kind in (5,10) else 1)
        fields[key] = kind,count,value

    tag(256,4,raw.WIDTH)
    tag(257,4,raw.HEIGHT)
    tag(258,3,16)
    tag(259,3,1)
    tag(262,3,32803)
    tag(271,2,b'Canon\0')
    tag(272,2,b'Canon EOS 5D Mark IV\0')
    tag(273,4,0)
    tag(274,3,1)
    tag(277,3,1)
    tag(278,4,raw.HEIGHT)
    tag(279,4,len(data))
    tag(284,3,1)
    tag(33421,3,2,2)
    tag(33422,1,0,1,1,2)
    tag(50706,1,1,4,0,0)
    tag(50707,1,1,1,0,0)
    tag(50708,2,b'Canon EOS 5D Mark IV Live View\0')
    tag(50714,4,black)
    tag(50717,4,white)
    tag(50718,5,1,1,4,3)
    # Same D65 coefficients as the stream exporter. WB is unspecified.
    matrix = (6446,-366,-864,-4436,12204,2513,-952,2496,6348)
    tag(50721,10,*(v for x in matrix for v in (x,10000)))
    tag(50778,3,21)
    header = bytearray(struct.pack('<2sHIH',b'II',42,8,len(fields)))
    offset = 14+12*len(fields)
    extra = bytearray()
    for key,(kind,count,value) in sorted(fields.items()):
        header.extend(struct.pack('<HHI',key,kind,count))
        if key==273:
            strip = len(header)
        if len(value)>4:
            header.extend(struct.pack('<I',offset+len(extra)))
            extra.extend(value)
            if len(extra)%2:
                extra.append(0)
        else:
            header.extend(value.ljust(4,b'\0'))
    header.extend(bytes(4))
    header.extend(extra)
    struct.pack_into('<I',header,strip,len(header))
    return header+data


def capture(stream, trigger, limit):
    """Arm on green-site motion or a return to the original sharpness."""
    previous = None
    peak = hits = count = 0
    soft = False
    for _ in range(limit):
        frame = stream.next_frame()
        if trigger=='now':
            return frame
        if frame.delta_us>200000:
            previous = None
            peak = hits = count = 0
            soft = False
        count += 1
        wide = trigger=='motion'
        sites = [(56+60*y)*raw.WIDTH+161+100*x if wide else
                 (276+20*y)*raw.WIDTH+753+20*x for y in range(12) for x in range(16)]
        green = [struct.unpack_from('<H',frame.data,i*2)[0] for i in sites]
        if wide:
            delta = [a-b for a,b in zip(green,previous or green)]
            mean = sum(delta)/len(delta)
            active = count>5 and sum(abs(x-mean) for x in delta)>=len(delta)*320
            previous = green
        else:
            contrast = sum(abs(a-struct.unpack_from('<H',frame.data,2*i+4)[0]) for a,i in zip(green,sites))
            score = contrast*128//sum(512+max(0,a-4096) for a in green)
            peak = max(peak,score)
            soft |= count>4 and peak>=8 and score*4<peak*3
            active = soft and score*10>=peak*9
        hits = hits+1 if active else 0
        if hits>=2:
            return frame
    raise ValueError('Trigger timeout')


if __name__=='__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('output', type=Path)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument('--live', action='store_true')
    source.add_argument('--frame', type=Path)
    p.add_argument('--trigger', choices=['now','motion','focus'], default='now')
    p.add_argument('--limit',type=int, default=250)
    p.add_argument('--black', type=int, default=4088)
    p.add_argument('--white', type=int, default=16383)
    a = p.parse_args()
    if a.output.exists() or a.output.suffix.lower()!='.dng' or not 1<=a.limit<=1500:
        p.error('Use a new DNG filename and a frame limit of 1 to 1500')
    try:
        if a.live:
            ptp = raw.PTP({(raw.OP,raw.NEXT):(raw.SIZE,)})
            try:
                with raw.Stream(ptp) as stream:
                    frame = capture(stream,a.trigger,a.limit)
                    data = bytes(frame.data)
            finally:
                ptp.close()
        else:
            if a.trigger!='now' or a.frame.stat().st_size!=raw.SIZE:
                p.error('Offline conversion requires one CH8 frame and no trigger')
            data = a.frame.read_bytes()
        payload = dng(data,a.black,a.white)
        with a.output.open('xb') as out:
            out.write(payload)
    except (ValueError, OSError, RuntimeError, ImportError) as exc:
        p.error(str(exc))
