import json,sys,re
import os
R=open(os.environ['ML_5D4_ROM'],'rb').read();B=0xFE000000
def s(a):
    if not (B<=a<B+len(R)): return None
    e=R.find(b'\0',a-B)
    if e<0 or e-(a-B)>200: return None
    return R[a-B:e].decode('latin1')
j=json.load(open(sys.argv[1]))
for row in j['probe_words']:
    w=[int(x,16) for x in row]
    t=w[0]
    tag=bytes([(t>>24)&255,(t>>16)&255])
    if tag==b'DL' and ((t>>8)&255)!=ord('E') or (t>>8)==0x444c48:
        if (t>>8)==0x444c48: print('HDR',[hex(x) for x in w[1:]]); continue
        f=s(w[2]); a=w[3]; sa=s(a) if a>=B else None
        print('%4d %08x  %-70s %s'%(t&0xffff, w[1], repr(f)[:70] if f else hex(w[2]), repr(sa)[:30] if sa else hex(a)))
    elif tag in (b'EX',b'H4',b'HK',b'EN'): print(row)
