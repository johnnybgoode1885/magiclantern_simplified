from pathlib import Path
import sys,subprocess,shutil
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
kit=Path(__file__).resolve().parent
if not __debug__: raise RuntimeError('requires debug assertions')
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
awake=int(sys.argv[3])
assert awake in (0,1)
y=int(sys.argv[2])
assert y in (0,540,1080,1616)
d=base/sys.argv[1]
def store_state(key,value):
 (d/key).write_text(json.dumps(value,indent=2))
with ctl.session() as req:
 d.mkdir()
 s=check(req);r=ctl.remote(req,'status');store_state('before.json',[s,r])
 assert s['resolution_code']==3 and s['fps_code']==25 and s['movie_select']==2 and s['live_view'] and not s['gui_state'] and s['b_free_bytes']>8*1024**3
 assert r['raw_enabled'] and not r['format']
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
import os
os.environ['ML5D4_USB_NATIVE']='1'
from usb5d4_ptp import PTP, OK
op=0xa1ed
page=0x52340050
size=12068*320
cam=PTP({(op,page,y):(size,), (op,page+1):range(4096,8*1024**2+1)})
def read(key):
    rc,data=cam.call(br.RAWUSB_OPCODE,br.RAW_PROGRESS)
    assert rc==OK and not data and cam.last_params[0]==br.RAW_PROGRESS
    v=cam.last_params[1:]
    print(key,v,flush=True)
    store_state(key+'.json',v)
    return v
armed=False
try:
    store_state("row.json",y)
    status=read('ready')
    assert status==(0,0,0,0)
    code,src=cam.call(op,page,y)
    assert code==OK and len(src)==size and cam.last_params==(size,)
    (d/'source.bin').write_bytes(src)
    reference=b''.join(src[i+112:i+112+11760] for i in range(0,size,12068))
    assert len(reference)==11760*320 and len(set(reference[:65536]))>32
    armed=True
    assert cam.call(op,page+2,0x44434931,awake)[0]==OK
    job=read('job')
    result=read('result')
    print([hex(a) for a in read('markers')])
    print([hex(a) for a in read("addresses")])
    read("pages")
    read("gates")
    pm=read("power")
    armed=False
    assert pm[2]==awake
    assert job[0]==0 and result[1:]==(1,0,0)
    code,image=cam.call(op,page+1)
    assert code==OK and len(image)==job[1] and cam.last_params==(job[1],)
    (d/'camera.lj92').write_bytes(image)
finally:
    try:
        if not cam.broken and not armed:
            assert read('cleanup')==(0,0,0,0)
    finally:
        cam.close()
    with ctl.session() as req:store_state('after.json',check(req))
decoded=subprocess.run([kit/'verify','6720','320'],input=image,capture_output=True,check=True).stdout
print('Decoded',len(decoded),'bytes, exact',decoded==reference)
assert decoded==reference
store_state('verified.json',dict(bytes=len(reference),sha256=hashlib.sha256(reference).hexdigest()))
