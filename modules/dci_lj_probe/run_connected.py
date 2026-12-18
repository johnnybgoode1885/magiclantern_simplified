from pathlib import Path
import sys,subprocess,shutil
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
kit=Path(__file__).resolve().parent
module=kit/'build/rawprobe.mo'
if not __debug__: raise RuntimeError('requires debug assertions')
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
d=base/sys.argv[1]
def store_state(key,value):
 (d/key).write_text(json.dumps(value,indent=2))
with ctl.session() as req:
 d.mkdir()
 s=check(req);r=ctl.remote(req,'status');store_state('before.json',[s,r])
 assert s['resolution_code']==3 and s['fps_code']==25 and s['movie_select']==2 and s['live_view'] and not s['gui_state'] and s['b_free_bytes']>8*1024**3
 assert r['raw_enabled'] and not r['format']
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(module))[0]==0x2001
 for phase in ('before_request','requested','released','witness'):
    rc,m=req(br.RAWUSB_OPCODE,br.RAW_PROGRESS,response_timeout=10000)
    assert rc==0x2001 and len(m)==20
    op,geo,pack,changes,error=struct.unpack('<5I',m)
    assert op==br.RAW_PROGRESS
    if phase=='witness':
        row=dict(ms=geo,callbacks=pack,sampled=changes,changed=error)
        store_state(phase+'.json',row)
        print(phase,row,flush=True)
        assert error<=max(changes-1,0) and changes<=pack
        break
    row=[hex(geo),hex(pack),list(changes.to_bytes(4,'little')),error]
    print(phase,row,flush=True)
    store_state(phase+'.json',row)
    if error>=4:break
 store_state('after.json',check(req))
