from pathlib import Path
import sys,subprocess,shutil
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
rx=importlib.import_module('5d4_raw4')
kit=Path(__file__).resolve().parent
assert __debug__
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
d=base/sys.argv[1];d.mkdir()
def store_state(key,value):
 (d/key).write_text(json.dumps(value,indent=2))
with ctl.session() as req:
 s=check(req);r=ctl.remote(req,'status');store_state('before.json',[s,r])
 assert s['resolution_code']==3 and s['fps_code']==25 and s['movie_select']==2 and s['live_view'] and not s['gui_state'] and s['b_free_bytes']>8*1024**3
 assert r['raw_enabled'] and not r['format']
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
 rc,m=req(br.RAWUSB_OPCODE,br.RAW_PROGRESS)
 assert rc==0x2001 and len(m)==20
 op,lo,hi,mask,num=struct.unpack('<5I',m)
 assert op==br.RAW_PROGRESS and lo+hi==num<=9
 print(lo,hi,mask,num)
 store_state('pool.json',[lo,hi,mask,num])
 store_state('after.json',check(req))
