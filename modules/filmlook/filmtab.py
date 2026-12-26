"""Maintainer-only. Film tables that M-Film rendered with spektrafilm (CC BY-SA 4.0)."""
import hashlib
import os
from pathlib import Path
import numpy as np

FILMS = Path(os.environ.get('ML_FILM_TABLES', Path.home()/'mfilm-canon-film-simulation/ml-dev/films'))
EXTRA = ['kodachrome64']        # added to the eight stocks of the M-Film model

EXPOSURE = .62


def render(rgb, key):
    """sRGB 0..255 in, sRGB 0..1 out. The table is 33 points over Cineon code,
    red fastest. White in the picture is set to white, as a slide scanner does.
    Without that the film base leaves it at 208 of 255. The exposure is lowered
    to keep middle gray close to where it was."""
    raw = (FILMS/'spektra'/(key+'.tab')).read_bytes()
    assert hashlib.sha256(raw).hexdigest()+'  '+key+'.tab' in (FILMS/'spektra.sha256').read_text()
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
