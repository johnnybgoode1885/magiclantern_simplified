import hashlib,importlib,sys,struct,json,time,zlib
from pathlib import Path
base=Path(__file__).resolve().parent
sys.path.insert(0,str(base.parents[2]/'magiclantern_simplified/tools'))
c=importlib.import_module('5d4_control')
b=c.bridge
if not __debug__:
 raise SystemExit("Run without -O so all preflight checks are active.")
formats=[line.split()[-1] for line in (base/"plan.h").read_text().splitlines() if line.startswith("#define FORMAT ")]
if formats!=['0']:
 raise SystemExit("Custom-table tests suspended after lost USB response. Do not retry.")
checks={name:sha for sha,name in (line.split() for line in (base/"SHA256SUMS").read_text().splitlines())}
for name in ("plan.h","rawprobe.mo","body.c"):
 if hashlib.sha256((base/name).read_bytes()).hexdigest()!=checks[name]:
  raise SystemExit("Kit mismatch: "+name)
res=int(next(v.split()[-1] for v in (base/"plan.h").read_text().splitlines() if v.startswith("#define RES ")))
d=Path(sys.argv[1]);d.mkdir()
def phase(action):
 with (d/'phases.jsonl').open('a') as f:
  print(json.dumps([time.monotonic_ns(),action]),file=f)
def save(n,a):
 (d/n).write_text(json.dumps(a,indent=2))
def state():
 a=c.run(req,'inspect');r=c.remote(req,'status')
 print({k:a[k] for k in ('live_view','gui_state','shutter_count','shutter_plus_lv','iso','shutter','assert_count','b_free_bytes')},r,flush=True)
 return a,r
def read(p,n):
 code,meta,data=req(b.RAWUSB_OPCODE,p,download=True)
 if code!=0x2001:return
 assert meta==struct.pack('<II',len(data),zlib.crc32(data))
 (d/n).write_bytes(data)
with c.session() as req:
 a,r=state();save('start.json',[a,r])
 assert a['mode']=='ptp' and a['live_view'] and a['movie_select']==2 and a['fps_code']==25 and a['b_free_bytes']>8*1024**3 and a['resolution_code']==res and not any(a[k] for k in ('recording','recording_custom','assert_count','streaming','selector_waiting','gui_state','mounted','file_writes'))
 assert r['recorder'] and r['raw_enabled'] and r['format']==0 and not (r['menu'] or r['busy'] or r['pending'])
 read(0x52415730,'before')
 phase('reload requested')
 reply=req(b.RAWUSB_OPCODE,b.RELOAD_PROBE,upload=b.module_payload(base/'rawprobe.mo'))
 phase(['reload reply',reply[0]])
 assert reply[0]==0x2001
 phase('probe requested')
 code,data=req(b.RAWUSB_OPCODE,b.RAW_PROGRESS,response_timeout=120000)
 phase(['probe reply',code,data.hex()])
 print(hex(code),data.hex(),flush=True)
 assert code==0x2001
 o=struct.unpack('<5I',data)
 print(o,flush=True);save('result.json',o)
 if o[1] & (1<<31):
  raise RuntimeError("Settings restoration incomplete. Check recorder idle and settings before continuing. Do not repeat the take.")
 def sample(label):
  code,page=req(b.RAWUSB_OPCODE,b.RAW_PROGRESS)
  assert code==0x2001 and len(page)==20
  pixels=struct.unpack('<5I',page)[1:]
  save(label+'.json',pixels)
  print(label,pixels,flush=True)
 sample('resultrow')
 time.sleep(2.35)
 sample('holdrow')
 phase("hold sampled")
 time.sleep(1.15)
 sample('expiryrow')
 phase("expiry sampled")
 code,page=req(b.RAWUSB_OPCODE,b.RAW_PROGRESS)
 assert code==0x2001 and len(page)==20
 rate=page[4:].split(bytes([0]))[0].decode('ascii')
 save('rate.json',rate)
 print('Video writes',rate,flush=True)
 scans=[]
 for i in range(32):
  code,page=req(b.RAWUSB_OPCODE,b.RAW_PROGRESS)
  assert code==0x2001 and len(page)==20
  a1,a2,count,gate=struct.unpack('<4I',page[4:])
  if not gate:continue
  scans.append([[ (v&1023)-1, ((v>>10)&1023)-1, v>>20] for v in (a1,a2)]+[count&65535,count>>16,gate&3,gate>>4&4095,gate>>16])
 save('red.json',scans)
 def read_layer(label):
  code,page=req(b.RAWUSB_OPCODE,b.RAW_PROGRESS)
  assert code==0x2001 and len(page)==20
  vals=list(struct.unpack('<4I',page[4:]))
  print(label,vals,flush=True)
  save(label+'.json',vals)
 read_layer('after_clear')
 time.sleep(2.05)
 read_layer('later')
 phase('late sampled')
 label=b''
 for _ in range(2):
  code,page=req(b.RAWUSB_OPCODE,b.RAW_PROGRESS)
  assert code==0x2001 and len(page)==20
  label+=page[4:]
 label=label.split(bytes([0]))[0].decode('ascii','replace')
 save('label.json',label)
 print('label',label,flush=True)
 end,s=state();save('end.json',[end,s]);print(c.stack(req))
 assert not (s['pending'] or s['busy'] or end['assert_count'])
 read(0x52415730,'after')
 for i,n in enumerate(('RAW4K.LOG','RAW4K.CSV','FHDPOLL.CSV')):read(0x52415718+i,n)
 # FHD25 line count is sampled timing telemetry. No probe writes it.
 if r!=s and res:
  assert end['resolution_code']==res and dict(r,lines_per_frame=s['lines_per_frame'],clocks_per_line=s['clocks_per_line'])==s
 elif r!=s:
  assert r['lines_per_frame'] in (1652,1653) and s['lines_per_frame'] in (1652,1653)
  assert r['clocks_per_line']==1210 and end['fps_code']==25 and end['resolution_code']==0
  assert dict(r,lines_per_frame=s['lines_per_frame'])==s
  phase(['timing samples',r['lines_per_frame'],s['lines_per_frame']])
 plan=(base/'plan.h').read_text().splitlines()
 count=16+int('#define WARM 1' in plan)
 count+=sum(any(line.startswith('#define '+key+' ') for line in plan)
            for key in ('EXTRA_RAW_BUFFER','RAW_STANDBY'))
 assert o[-1]==(1<<count)-1
# RAWUSB_FILE_LIMIT is 512 KiB. Preserve the accumulated recorder log
# and read it through a temporary read-only Files lease after the take.
if not (d/'RAW4K.LOG').exists():
 st=importlib.import_module('5d4_storage')
 with c.session() as req:
  a,r=state()
  assert a['mode']=='ptp' and not any(a[k] for k in ('mounted','file_writes','streaming','recording','recording_custom','assert_count'))
  assert not (r['busy'] or r['pending'])
  assert c.run(req,'mode',mode='files')['mode']=='files'
 try:
  time.sleep(.3)
  p=st.PTP()
  try:fs=st.ModuleBackend(p,writable=False,lease=True)
  except BaseException:p.close();raise
  try:
   path=['B','ML','LOGS','RAW4K.LOG']
   size=fs.stat(path).size
   assert 0<size<=4*1024**2
   data=fs.read(path,0,size)
   assert len(data)==size
   with (d/'RAW4K.LOG').open('xb') as out:out.write(data)
   phase(['read log through Files',size])
  finally:fs.close()
 finally:
  with c.session() as req:assert c.run(req,'mode',mode='ptp')['mode']=='ptp'
