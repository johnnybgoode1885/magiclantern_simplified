# Build a position-independent RAM copy of ROM Thumb code [LO,..) entered at ENTRIES.
# External bl/blx/b.w are redirected to 8-byte veneers (ldr.w pc,[pc,#0]; .word target).
import sys, struct, json
from capstone import *
from capstone.arm import *
import os
R=open(os.environ['ML_5D4_ROM'],'rb').read(); B=0xFE000000
md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); md.detail=True
LO=0xfe3b2000; LIMIT=0xfe3b4c00
ENTRIES=[0xfe3b4b24]
def one(a): return next(md.disasm(R[a-B:a-B+4],a),None)
seen={}; work=list(ENTRIES); ext=[]; refs=[]; tables=[]
while work:
    a=work.pop()
    while LO<=a<LIMIT and a not in seen:
        i=one(a); assert i, hex(a)
        seen[a]=i; m=i.mnemonic; ops=i.operands; nxt=a+i.size
        if m in ('tbb','tbh'):
            p=seen[max(x for x in seen if x<a and seen[x].mnemonic.startswith('b') )] # bhs guard
            c=[seen[x] for x in sorted(seen) if x<a][-2]
            assert c.mnemonic.startswith('cmp'), c
            n=c.operands[1].imm
            tb=a+4; tables.append((tb,n,m))
            for k in range(n):
                off=R[tb-B+k] if m=='tbb' else struct.unpack_from('<H',R,tb-B+2*k)[0]
                work.append(tb+2*off)
            break
        if (m.startswith('b') or m.startswith('cb')) and not m.startswith(('bic','bfi','bfc','bx','blx r')) and ops and ops[-1].type==ARM_OP_IMM:
            t=ops[-1].imm & 0xffffffff  # Normalize signed Capstone branch targets.
            if m in ('bl','blx'):
                if m=='bl' and LO<=t<LIMIT: work.append(t)
                else: ext.append((a,m,t))
                a=nxt; continue
            if LO<=t<LIMIT: work.append(t)
            else: ext.append((a,m,t))
            if m in ('b','b.w'): break
            a=nxt; continue
        if 'pc' in i.op_str and (m.startswith('pop') ): break
        if m=='bx' or m=='blx' and False: break
        if m=='bx': break
        # pc-relative data refs
        if m.startswith('adr'):
            refs.append(((a+4)&~3)+ops[1].imm)
        elif m.startswith('ldr') and len(ops)>1 and ops[1].type==ARM_OP_MEM and ops[1].mem.base==ARM_REG_PC:
            refs.append(((a+4)&~3)+ops[1].mem.disp)
        elif 'pc' in i.op_str and m not in ('push','push.w'):
            print('WARN pc use',hex(a),m,i.op_str)
        a=nxt
assert min(refs)>=LO, hex(min(refs))
HI=max([max(seen)+4]+[r+64 for r in refs])   # strings: assume <=64 bytes past ref
HI=(HI+3)&~3
print('code',len(seen),'instrs; copy',hex(LO),'..',hex(HI),hex(HI-LO),'bytes; ext',len(ext),'tables',[(hex(t),n) for t,n,_ in tables])
blob=bytearray(R[LO-B:HI-B])
targets=sorted(set((t if m=='blx' else t|1) for _,m,t in ext))
vbase=len(blob); vofs={}
for k,t in enumerate(targets):
    vofs[t]=vbase+8*k
    blob+=struct.pack('<HHI',0xf8df,0xf000,t)   # ldr.w pc,[pc,#0]; .word t
def enc_bl(src,dst,link):
    off=dst-(src+4); assert -(1<<24)<=off<(1<<24) and off%2==0
    S=(off>>24)&1; I1=(off>>23)&1; I2=(off>>22)&1; imm10=(off>>12)&0x3ff; imm11=(off>>1)&0x7ff
    J1=(~I1^S)&1; J2=(~I2^S)&1
    h1=0xf000|(S<<10)|imm10; h2=(0xd000 if link else 0x9000)|(J1<<13)|(J2<<11)|imm11
    return struct.pack('<HH',h1,h2)
def enc_bcond(src,dst,cond):
    off=dst-(src+4); assert -(1<<20)<=off<(1<<20)
    S=(off>>20)&1; J2=(off>>19)&1; J1=(off>>18)&1; imm6=(off>>12)&0x3f; imm11=(off>>1)&0x7ff
    return struct.pack('<HH',0xf000|(S<<10)|(cond<<6)|imm6,0x8000|(J1<<13)|(J2<<11)|imm11)
CC={'eq':0,'ne':1,'hs':2,'lo':3,'mi':4,'pl':5,'vs':6,'vc':7,'hi':8,'ls':9,'ge':10,'lt':11,'gt':12,'le':13}
for a,m,t in ext:
    o=a-LO; size=seen[a].size; dst=vofs[t if m=='blx' else t|1]
    if m in ('bl','blx'): blob[o:o+4]=enc_bl(o,dst,True)
    elif m=='b.w': blob[o:o+4]=enc_bl(o,dst,False)
    elif m.startswith('b') and size==4: blob[o:o+4]=enc_bcond(o,dst,CC[m[1:3]])
    else: raise SystemExit('cannot fix %s %s at %x'%(m,hex(t),a))
# patch: pool size immediate
P=0xfe3b44f2; i=seen[P]; assert i.mnemonic=='mov.w' and i.operands[1].imm==0x2300000, i
# patch: H.264 level for resolution mode 3 (4K): SetupParam's mov.w r12,#0x29 -> #0x33 (level 5.1)
L=0xfe3b3264; assert L in seen and blob[L-LO:L-LO+4]==bytes.fromhex('4ff0290c'), blob[L-LO:L-LO+4].hex()
blob[L-LO+2]=0x33
# optional patch: resolution mode 3 frame size (W,H) via env H4K_DIMS=WxH, for codec limit tests
import os
def enc_movw(rd,imm):
    i=(imm>>11)&1; imm4=(imm>>12)&0xf; imm3=(imm>>8)&7; imm8=imm&0xff
    return struct.pack('<HH',0xf240|(i<<10)|imm4,(imm3<<12)|(rd<<8)|imm8)
if os.environ.get('H4K_DIMS'):
    W,H=[int(x) for x in os.environ['H4K_DIMS'].split('x')]
    for wa,ha in ((0xfe3b44aa,0xfe3b44b2),(0xfe3b481e,0xfe3b4826),(0xfe3b4aa8,0xfe3b4ab0)):
        for a,v,old in ((wa,W,0x1000),(ha,H,0x870)):
            i=seen[a]; assert i.mnemonic=='movw' and i.operands[1].imm==old, i
            rd=i.operands[0].reg-ARM_REG_R0
            blob[a-LO:a-LO+4]=enc_movw(rd,v)
            j=next(md.disasm(bytes(blob[a-LO:a-LO+4]),a)); assert j.operands[1].imm==v, j
    print('dims',W,H)
# patch: SetupParam fills the codec param block's width (+0x44), height (+0x48) and bitrate (+0x54, kbps)
# only for modes 0 (1080p) and 1 (720p); for mode 3 they stay unset. Our blob only runs for 4K, so send
# every mode down the 1080p path and change its numbers to 4K.
def put(a,old,new):
    assert blob[a-LO:a-LO+len(old)]==old, (hex(a),blob[a-LO:a-LO+len(old)].hex())
    blob[a-LO:a-LO+len(new)]=new
put(0xfe3b3094,bytes.fromhex('57d1'),bytes.fromhex('00bf'))           # bne mode!=0 -> nop
put(0xfe3b313a,enc_movw(0,0x780),enc_movw(0,0x1000))                 # width 4096
put(0xfe3b3140,enc_movw(0,0x438),enc_movw(0,0x870))                  # height 2160
put(0xfe3b331c,struct.pack("<I",90000),struct.pack("<I",int(os.environ.get("H4K_ALLI_KBPS","300000"))))      # ALL-I 24/25/30p: 90 -> 300 Mbps
put(0xfe3b3112,enc_movw(0,0x7530),enc_movw(0,0xea60))                # IPB 24/25/30p: 30 -> 60 Mbps
put(0xfe3b3118,enc_movw(0,0x2ee0),enc_movw(0,0x7530))                # IPB light: 12 -> 30 Mbps
# patch: stream buffers. SetupParam reserves +0x00/+0x04/+0xB4 at 16 MiB each (+0xB8 = 8 MiB). The MOV writer
# flushes one GOP chunk (12-13 frames) per buffer; 4K I-frames are 1.3-2 MB, so a chunk passes 16 MiB after
# about a second and recording dies. Double them (32 MiB, +0xB8 16 MiB); the mrrsc pool has ~195 MB spare.
if os.environ.get('H4K_BUF16')!='1':
    put(0xfe3b2ef4,bytes.fromhex('4ff0807a'),bytes.fromhex('4ff0007a'))   # mov.w r10,#0x1000000 -> #0x2000000
    put(0xfe3b2f0c,bytes.fromhex('4ff40000'),bytes.fromhex('4ff08070'))   # mov.w r0,#0x800000 -> #0x1000000
meta={'lo':LO,'level_mov':L-LO,'entry_FE3B4B24':0xfe3b4b24-LO,'pool_mov':P-LO,'size':len(blob),'veneers':{hex(t):vofs[t] for t in targets}}
open('blob.bin','wb').write(blob); json.dump(meta,open('meta.json','w'),indent=1)
print(json.dumps(meta)[:300])
# sanity: verify all branches in copy now land inside blob
md2=Cs(CS_ARCH_ARM,CS_MODE_THUMB); md2.detail=True
bad=0
for a in seen:
    o=a-LO; j=next(md2.disasm(bytes(blob[o:o+4]),o),None)
    if j and j.mnemonic.startswith(('b','cb')) and not j.mnemonic.startswith(('bic','bfi','bfc','bx')) and j.operands and j.operands[-1].type==ARM_OP_IMM:
        if not (0<=j.operands[-1].imm<len(blob)): bad+=1; print('BAD',hex(a),j.mnemonic,j.op_str)
print('bad',bad)
