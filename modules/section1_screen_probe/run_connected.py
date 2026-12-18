from pathlib import Path
import sys,struct,subprocess,json
sys.path.insert(0,str(Path('data/usb-logs/section1-first-run').resolve()))
from body import *
kit=Path(__file__).resolve().parent
assert __debug__
subprocess.run(['sha256sum','-c','SHA256SUMS'],cwd=kit,check=True,stdout=subprocess.DEVNULL)
out=base/'screens'/sys.argv[1];out.mkdir(parents=True)
with ctl.session() as req:
 a=check(req)
 (out/'start.json').write_text(json.dumps(a))
 assert a['movie_select']==2 and a['fps_code']==25 and a['resolution_code'] in (0,3)
 assert req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))[0]==0x2001
 def page():
  rc,m=req(br.RAWUSB_OPCODE,br.RAW_PROGRESS)
  assert rc==0x2001 and len(m)==20 and struct.unpack_from('<I',m)[0]==br.RAW_PROGRESS
  return m[4:]
 (out/'attempt').touch(exist_ok=False)
 data=page()
 n,b,g,f=struct.unpack('<4I',data)
 print(n,b,g,hex(f),flush=True)
 (out/'reply').write_bytes(data)
 assert 0<n<=60000
 raw=b''.join(page() for i in range(0,n,16))[:n]
 (out/'rle').write_bytes(raw)
 (out/'end.json').write_text(json.dumps(check(req)))
colors=[bytes.fromhex(c) for c in ('000000','585868','00ff00','00ffff','ff3030','ff00ff','ffdd00','ffffff')]
pixels=b''.join(colors[v&7]*(1+(v>>3)) for v in raw)
assert len(pixels)==480*270*3
subprocess.run(['convert','-size','480x270','-depth','8','rgb:-',str(out/'screen.png')],input=pixels,check=True)
