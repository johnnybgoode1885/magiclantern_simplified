from pathlib import Path
import sys,subprocess
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
kit=Path(__file__).resolve().parent
assert __debug__
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
out=base/sys.argv[1];out.mkdir()
def state(req,key):
 a=check(req);r=ctl.remote(req,'status')
 (out/key).write_text(json.dumps([a,r],indent=2))
 print(r,flush=True)
 assert a['movie_select']==2 and a['movie_mode'] and a['live_view'] and a['fps_code']==25 and not a['gui_state'] and not a['resolution_code']
 return r
with ctl.session() as req:
 r=state(req,'start.json')
 assert r['format']==int((kit/'plan.h').read_text().split()[2])
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
 (out/'attempt').open('x').write('one')
 code,data=req(br.RAWUSB_OPCODE,br.RAW_PROGRESS,response_timeout=20000)
 assert code==0x2001
 reply=struct.unpack('<5I',data)
 (out/'reply').write_text(json.dumps(reply))
 print([hex(v) for v in reply],flush=True)
 time.sleep(1)
 state(req,'end.json')
