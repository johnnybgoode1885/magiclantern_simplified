from pathlib import Path
import sys,subprocess,shutil
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
rx=importlib.import_module('5d4_raw4')
kit=Path(__file__).resolve().parent
assert __debug__
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
n=int(sys.argv[2])
assert 2<=n<=1500 and shutil.disk_usage(base).free>2*n*rx.SIZE+1024**3
d=base/sys.argv[1];d.mkdir()
def store_state(key,value):
 (d/key).write_text(json.dumps(value,indent=2))
with ctl.session() as req:
 s=check(req);r=ctl.remote(req,'status');store_state('before.json',[s,r])
 assert s['resolution_code']==3 and s['fps_code']==25 and s['movie_select']==2 and s['live_view'] and not s['gui_state'] and s['b_free_bytes']>8*1024**3
 assert r['raw_enabled'] and not r['format']
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
cam=rx.PTP({(rx.OP,rx.NEXT+0x20):(rx.SIZE,)})
def probe():
 code,data=cam.call(br.RAWUSB_OPCODE,br.RAW_PROGRESS)
 assert code==rx.OK and not data and len(cam.last_params)==5 and cam.last_params[0]==br.RAW_PROGRESS
 print(cam.last_params,flush=True)
 return cam.last_params
try:
 start=probe();store_state('start.json',start)
 assert start[1:]==(1,0,0,0)
 print(rx.receive(cam,d/'take',n,idle=True),flush=True)
finally:
 try:
  if not cam.broken:
   result=probe();store_state('cleanup.json',result)
   assert not result[1] and not result[4]
 finally:cam.close()
 with ctl.session() as req:
  s=check(req);r=ctl.remote(req,'status');store_state('end.json',[s,r])
  assert r['raw_enabled'] and not r['format']
