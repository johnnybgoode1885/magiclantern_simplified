from pathlib import Path
import sys,os,subprocess
os.environ['ML5D4_USB_NATIVE']='1'
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
kit=Path(__file__).resolve().parent
if not __debug__: raise RuntimeError()
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
d=base/sys.argv[1]
d.mkdir()
with ctl.session() as req:
 s=check(req)
 (d/'before.json').write_text(json.dumps(s))
 assert s['live_view'] and s['movie_select']==2 and s['resolution_code']==3 and s['fps_code']==25
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
from usb5d4_ptp import PTP, OK
op=0xa1ed
key=0x52340050
cam=PTP({(op,key):(7434*1440,), (op,key+1):range(4096,16*1024**2+1), (op,key+2):(7434*720,), (op,key+4):range(4096,16*1024**2+1), (op,key+5):range(4096,16*1024**2+1), (op,key+3):range(4096,16*1024**2+1)})
def row(i):
    code,data=cam.call(br.RAWUSB_OPCODE,br.RAW_PROGRESS)
    assert code==OK and not data and cam.last_params[:2]==(br.RAW_PROGRESS,i)
    result=cam.last_params[2:]
    print(i,result,flush=True)
    (d/f'{i}.json').write_text(json.dumps(result))
    return result
try:
    rows=[row(i) for i in range(1,50)]
    if not rows[0][0]:
        for i,name in enumerate(['source.bin','camera.lj92','lower.bin','lower.lj92','penultimate0.lj92','penultimate2.lj92']):
            code,data=cam.call(op,key+i)
            assert code==OK
            if i<4:assert len(data)==(7434*1440,rows[12][0],7434*720,rows[32][0])[i]
            (d/name).write_bytes(data)
finally:
    try:
        if not cam.broken and "rows" in locals():
            cleanup=row(50)
            for i in range(51,108):row(i)
    finally:
        cam.close()
    with ctl.session() as req:(d/'after.json').write_text(json.dumps(check(req)))
assert cleanup==(0,0,0), "Retained state. No reload before recovery."
assert not rows[0][0]
src=(d/'source.bin').read_bytes()
ref=b''.join(src[i+112:i+7280] for i in range(0,len(src),7434))
raw=subprocess.run([kit/'verify','4096','1440'],input=(d/'camera.lj92').read_bytes(),capture_output=True,check=True).stdout
assert len(raw)==1440*7168
print("top exact",raw==ref,"matching bytes",sum(a==b for a,b in zip(raw,ref)))
exact=raw==ref
src=(d/'lower.bin').read_bytes()
ref=b''.join(src[i+112:i+7280] for i in range(0,len(src),7434))
raw=subprocess.run([kit/'verify','4096','720'],input=(d/'lower.lj92').read_bytes(),capture_output=True,check=True).stdout
assert raw==ref
print('4096x720 exact',len(raw))
assert exact
for i,name in enumerate(['camera','lower']):
    assert (d/('penultimate'+str(i*2)+'.lj92')).read_bytes()==(d/(name+'.lj92')).read_bytes()
print('both pairs identical')
