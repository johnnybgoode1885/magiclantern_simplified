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
 for i in range(1,25):
    code,data=req(br.RAWUSB_OPCODE,br.RAW_PROGRESS,response_timeout=16000)
    assert code==0x2001 and len(data)==20
    op,n,*row=struct.unpack('<5I',data)
    assert op==br.RAW_PROGRESS and n==i
    print(n,row,flush=True)
    (d/f'{n}.json').write_text(json.dumps(row))
 (d/'after.json').write_text(json.dumps(check(req)))
 assert row==[1,0,0], 'retained state, no reload'
