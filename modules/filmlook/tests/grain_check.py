"""grain.py against its own claims: rms through a 48 um hole, tone, layers, names, files."""
from pathlib import Path
import subprocess,sys,tempfile
import numpy as np
from PIL import Image
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import grain as G
for width in (6720,4000,1920):
    pitch=36000/width;n=G.noise((2048,2048),pitch,np.random.default_rng(1));r=24/pitch
    f=np.fft.rfft2(n);y,x=np.indices(n.shape);y=np.minimum(y,2048-y);x=np.minimum(x,2048-x)
    # hole with a soft edge, area exact
    hole=np.clip(r+.5-np.hypot(x,y),0,1);hole/=hole.sum()
    rms=np.fft.irfft2(f*np.fft.rfft2(hole),n.shape).std();print('width',width,'rms through 48 um %.2f, pixel to pixel %.2f'%(rms,n.std()));assert .75<rms<1.1
flat=np.full((1200,1800,3),128,np.uint8);big=np.full((600,6188,3),120,np.uint8)
d=G.add(big,G.listed('Konica Centuria Super 200',17)).astype(float)-120
print('Centuria at 17 years, 5.8 um pixels: noise %.1f, neighbor corr %.2f, color corr %.2f. Scans: about 5, 0.72, 0.8'%(d.mean(2).std(),np.corrcoef(d[:,1:,1].ravel(),d[:,:-1,1].ravel())[0,1],np.corrcoef(d[...,1].ravel(),d[...,2].ravel())[0,1]))
assert 3<d.mean(2).std()<6
for v in (0,255): assert (G.add(np.full((64,64,3),v,np.uint8),40)==v).all()
assert abs(G.add(flat,40).mean()-128)<.3
assert G.listed('Kodak Ektar 100')==4 and G.listed('Kodak Ektar 100',17)==6 and G.listed('Konica Centuria Super 200',17)==15 and G.listed('Kodak Tri-X 400',30)==40 and not G.listed('Canon Standard')
with tempfile.TemporaryDirectory() as d:
    p=Path(d)/'a.jpg';e=Image.Exif();e[271]='Canon';Image.fromarray(flat).save(p,exif=e);before=p.read_bytes()
    for _ in range(2): subprocess.run([sys.executable,'-B',G.__file__,'Kodak Ektar 100',p],check=True)
    assert p.read_bytes()==before and Image.open(Path(d)/'a-grain.jpg').getexif()[271]=='Canon'
print('Grain tool passed')
