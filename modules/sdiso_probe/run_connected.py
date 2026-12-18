"""Manual unplugged capture. One saved session, no remote recording command."""
from pathlib import Path
import importlib,sys,time,struct,json,hashlib,zlib
if not __debug__:raise RuntimeError('enable checks')
kit=Path(__file__).resolve().parent
sys.path.insert(0,str(Path('../magiclantern_simplified/tools').resolve()))
c=importlib.import_module('5d4_control')
br=c.bridge
st=importlib.import_module('5d4_storage')
def state(req):
 a=c.run(req,'inspect')
 r=c.remote(req,'status')
 print({k:a[k] for k in ('mode','movie_mode','live_view','gui_state','battery_bars','assert_count','uptime_ms','b_free_bytes')},r,flush=True)
 assert a['mode']=='ptp' and not any(a[k] for k in ('recording','recording_custom','file_writes','mounted','streaming','selector_waiting','assert_count'))
 assert r['recorder'] and not (r['pending'] or r['busy'] or r['menu'])
 return a,r
def guard(a,r):
 assert a['battery_bars']>=3 and a['b_free_bytes']>8*1024**3
 assert a['movie_select']==2 and a['live_view'] and a['movie_mode'] and a['fps_code']==25 and a['resolution_code']==0 and not a['gui_state']
 assert r['raw_enabled'] and r['format']==1
def store(d,n,a):
 with (d/n).open('x') as f:json.dump(a,f,indent=2)
def readfiles(d,pre):
 ref=Path('data/usb-logs/raw-fast-first-run/after')
 with c.session() as req:
  a,r=state(req)
  if pre:guard(a,r)
  assert c.run(req,'mode',mode='files')['mode']=='files'
 try:
  time.sleep(.4)
  p=st.PTP()
  try:f=st.ModuleBackend(p,writable=False,lease=True)
  except BaseException:p.close();raise
  try:
   if pre:
    for n in ['mlv_lite.mo','rawusb.mo','5D4_133.sym','autoexec.bin']:
     path=['B']+([] if n=='autoexec.bin' else ['ML','MODULES'])+[n]
     node=f.stat(path)
     assert node and node.size==(ref/n).stat().st_size and f.read(path,0,node.size)==(ref/n).read_bytes(),n
    assert f.stat(['B','ML','MODULES','rawprobe.tmp']) is None
   path=['B','ML','LOGS','RAW4K.LOG']
   node=f.stat(path)
   assert (pre and not node) or 0<node.size<12*1024**2
   data=f.read(path,0,node.size) if node else b''
   assert not node or len(data)==node.size
   with (d/('initial.LOG' if pre else 'RAW4K.LOG')).open('xb') as dst:dst.write(data)
  finally:f.close()
 finally:
  with c.session() as req:assert c.run(req,'mode',mode='ptp')['mode']=='ptp'
def progress(req):
 code,msg=req(br.RAWUSB_OPCODE,br.RAW_PROGRESS,response_timeout=15000)
 assert code==0x2001
 cmd,tag,*vals=struct.unpack('<5I',msg)
 assert cmd==br.RAW_PROGRESS and tag>>8==0x534449
 print('stage',tag&255,vals,flush=True)
 return [tag&255,*vals]
def main():
 action=sys.argv[1];d=Path(sys.argv[2])
 assert action in ('prepare','restore','logs','status')
 for row in (kit/'SHA256SUMS').read_text().splitlines():
  h,n=row.split()
  assert hashlib.sha256((kit/n).read_bytes()).hexdigest()==h
 if action=='status':
  with c.session() as req:state(req)
  return
 if action=='prepare':
  d.mkdir(parents=True)
  readfiles(d,True)
  with c.session() as req:
   a,r=state(req);guard(a,r)
   store(d,'before.json',[a,r])
   code,_=req(br.RAWUSB_OPCODE,br.RELOAD_PROBE,upload=br.module_payload(kit/'rawprobe.mo'))
   assert code==0x2001
   old=progress(req);assert old[0]==1
   store(d,'original.json',[(old[1+i//8]>>(4*(i%8)))&15 for i in range(18)])
   armed=progress(req);store(d,'configured.json',armed)
   assert armed[0]==2
   a,r=state(req);guard(a,r)
   assert r['sound']==0 and r['verify']==1
   store(d,'configured-state.json',[a,r])
  return
 if action=='restore':
  assert json.loads((d/'configured.json').read_text())[0]==2 and not (d/'restored.json').exists()
  with c.session() as req:
   a,r=state(req)
   old,orig=json.loads((d/'before.json').read_text())
   assert a['uptime_ms']>=old['uptime_ms'] and r['verify']==1 and r['sound']==0
   restored=progress(req);assert restored==[4,0,0,0]
   store(d,'restored.json',restored)
   a,r=state(req);store(d,'after.json',[a,r])
   assert all(r[k]==orig[k] for k in ['format','sound','verify','raw_enabled'])
 readfiles(d,False)
 old=(d/'initial.LOG').read_bytes();full=(d/'RAW4K.LOG').read_bytes()
 assert full.startswith(old)
 (d/'new.LOG').write_bytes(full[len(old):])
 print('new bytes',len(full)-len(old),'sessions',full[len(old):].count(b' FHD-LJ92 '))
if __name__=='__main__':main()
