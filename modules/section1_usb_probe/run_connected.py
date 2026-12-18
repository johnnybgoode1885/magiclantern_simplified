from pathlib import Path
import sys,subprocess,shutil
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
rx=importlib.import_module('5d4_raw4')
kit=Path(__file__).resolve().parent
assert __debug__
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
n=int(sys.argv[2]);assert 0<=n<=1500 and shutil.disk_usage(base).free>max(5*1024**3,2*n*rx.SIZE+1024**3)
d=base/sys.argv[1];d.mkdir()
def store_state(key,value):
 (d/key).write_text(json.dumps(value,indent=2))
with ctl.session() as req:
 s=check(req);r=ctl.remote(req,'status');store_state('before.json',[s,r])
 assert s['resolution_code']==3 and s['fps_code']==25 and s['movie_select']==2 and s['live_view'] and not s['gui_state'] and s['b_free_bytes']>8*1024**3
 assert r['raw_enabled'] and not r['format']
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
cam=rx.PTP({(rx.OP,rx.NEXT):(rx.SIZE,)})
def probe():
 code,data=cam.call(br.RAWUSB_OPCODE,br.RAW_PROGRESS)
 assert code==rx.OK and not data and len(cam.last_params)==5 and cam.last_params[0]==br.RAW_PROGRESS
 print(cam.last_params,flush=True)
 return cam.last_params
try:
 (d/'attempt').touch(exist_ok=False)
 reply=probe()
 store_state('start.json',reply)
 try:
  assert reply[1:]==(2,5,3,1)
  # Let Canon complete its recording startup allocation before reserving RAW slots.
  time.sleep(.85)
  if n<=1:
   if n:
    slots,_=rx.command(cam,rx.HELLO+5,1)
    print('reserved',slots,flush=True)
   time.sleep(4.4)
  else:
   report=rx.receive(cam,d/'take',n)
   print(report,flush=True)
 finally:
  if not cam.broken:
   for j in range(100):
    result=probe()
    store_state('cleanup.json',result)
    if result[1]==4:break
    if result[1]==3 and not (result[2]&4) and result[4]&1:
     break
    time.sleep(.25)
   assert result[1]==4
   rows=[]
   for k in range(1321):
    row=probe()[1:]
    if row[:2]==(5,k) and row[2:]==(0,0):break
    rows.append(row)
   else:raise ValueError("bad sample count")
   store_state('movie.json',rows)
finally:
 cam.close()
 # The key acknowledgement alone cannot exclude a delayed Canon start.
 with ctl.session() as req:
  for k in range(36):
   s=ctl.run(req,'inspect')
   if s['recording']==2 and s['movie_select']==2 and s['live_view'] and s['resolution_code']==3 and not s['recording_custom'] and not s['assert_count']:
    if not (d/'stop.attempt').exists():
     (d/'stop.attempt').touch(exist_ok=False)
     code,_=req(0x9110,upload=struct.pack('<III',12,0xd1b8,0))
     print('EOS stop',code,flush=True)
   if k>=4 and not s['recording'] and not s['file_writes']:
    r=ctl.remote(req,'status')
    if not r['busy']:break
   time.sleep(.25)
  s=check(req);r=ctl.remote(req,'status');store_state('end.json',[s,r])
  assert r['raw_enabled'] and not r['format']
