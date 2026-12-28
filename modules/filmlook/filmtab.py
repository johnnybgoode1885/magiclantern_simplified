"""Sample M-Film stocks for Filmlook. See SOURCES.md for data licenses."""
import hashlib
import os
import sys
from pathlib import Path
import numpy as np

FILMS = Path(os.environ.get('ML_FILM_TABLES', Path.home()/'mfilm-canon-film-simulation/ml-dev/films'))
sys.path.insert(0, str(FILMS))
import films, filmluts, lut, spektra

# Never move the first nine menu entries. Their indices are saved on card.
ORIGINAL = "portra400 cinestill800t ektar100 gold200 superia400 velvia50 hp5 trix400".split()
EXTRA = ['kodachrome64'] + [k for k in films.FILMS if k not in ORIGINAL and k != 'kodachrome64']

EXPOSURE = .62


def render(rgb, key):
    """sRGB 0..255 in, sRGB 0..1 out. The table is 33 points over Cineon code,
    red fastest. White in the picture is set to white, as a slide scanner does.
    Without that the film base leaves it at 208 of 255. The exposure is lowered
    to keep middle gray close to where it was."""
    if key == 'cinestill400t':
        return cine400(np.asarray(rgb, np.float64)/255)
    if key not in spektra.KEYS:
        # These cubes already expect a finished photo, not a linear RAW.
        path = FILMS/'luts'/films.FILMS[key]['lut']
        rel = 'luts/' + path.relative_to(FILMS/'luts'/'filmluts').as_posix()
        if hashlib.sha256(path.read_bytes()).hexdigest() != filmluts.sums()[rel]:
            raise ValueError('Unpinned film LUT: ' + key)
        return lut.load(path, 'photo').apply_encoded(np.asarray(rgb)/255)
    base = Path(os.environ.get('ML_K64_TABLES', FILMS)) if key == 'kodachrome64' else FILMS
    raw = (base/'spektra'/(key+'.tab')).read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if digest+'  '+key+'.tab' not in (base/'spektra.sha256').read_text():
        raise ValueError('Unpinned spektrafilm table: ' + key)
    t = np.frombuffer(raw, np.uint8).reshape(33, 33, 33, 3).astype(np.float64)/255
    x = np.concatenate([np.asarray(rgb, np.float64).reshape(-1, 3), [[255]*3]])/255
    x = np.where(x <= .04045, x/12.92, ((x+.055)/1.055)**2.4)*EXPOSURE
    black = 10**((95-685)*.002/.6)
    p = np.clip((300*np.log10(x*(1-black)+black)+685)/1023, 0, 1)*32
    lo = np.minimum(p.astype(int), 31)
    f = p-lo
    out = 0
    for n in range(8):
        d = np.array([n & 1, n >> 1 & 1, n >> 2])
        w = np.where(d, f, 1-f).prod(-1)[..., None]
        i = lo+d
        out = out+w*t[i[..., 2], i[..., 1], i[..., 0]]
    return np.clip(out[:-1]*.98/out[-1].max(), 0, 1).reshape(np.shape(rgb))


def cine400(x):
    """M-Film's public CineStill 400T model when the optional S-Log cube is absent."""
    f = films.FILMS['cinestill400t']
    x = np.where(x <= .04045, x/12.92, ((x+.055)/1.055)**2.4)
    luma = np.array([.2126, .7152, .0722])
    y = (x @ luma)[..., None]
    lin = np.maximum(1e-6, y + (x-y)*f['sat'])
    span = np.subtract(f['white'], f['black'])
    t = (np.log2(lin/.18)-f['pivot'])*4*f['contrast']/span
    rgb = f['black'] + span/(1+np.exp(-t))
    def polar(a):
        y = a @ luma
        return (a[..., 2]-y)/1.8556 + 1j*(a[..., 0]-y)/1.5748
    ref = dict(zip(('cyan','blue','red','orange'), polar(np.array(
        [[0,1,1],[0,0,1],[1,0,0],[1,.5,0]]))))
    z = polar(rgb)
    shift = 1
    for src, dst, amount, chroma in f['hues']:
        d = np.angle(z/ref[src])/np.deg2rad(35)
        w = np.exp(-.5*d*d)*np.minimum(1,abs(z)/.04)
        shift *= (1+w*(chroma-1))*np.exp(1j*w*amount*np.angle(ref[dst]/ref[src]))
    z *= shift
    y = rgb @ luma
    r, b = y+1.5748*z.imag, y+1.8556*z.real
    return np.stack((r,(y-luma[0]*r-luma[2]*b)/luma[1],b),-1)
