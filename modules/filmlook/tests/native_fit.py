"""Offline feasibility only. No camera I/O or register payloads.

Fit a shared 32-knot curve between two RGB matrices to each in-camera LUT.
Input/output range, clipping, ordering and gain scaling are hypotheses.
"""
from pathlib import Path
import subprocess,tempfile
import numpy as np

def tables():
    with tempfile.TemporaryDirectory() as d:
        binary=Path(d)/'catalog'
        subprocess.run(['cc','-O2','-x','c','-I',str(Path(__file__).resolve().parents[1]),'-','-o',binary],check=True,input=b"""
#include <stdio.h>
#include "color.h"
int main(void) {
    unsigned char rgb[729][3];
    for(int i=0;i<STOCKS;i++) fwrite(stocks[i].rgb,3,729,stdout);
    for(int i=0;i<BUILTINS-STOCKS;i++){recipe_table(i,rgb);fwrite(rgb,3,729,stdout);}
}
""")
        return np.frombuffer(subprocess.check_output([binary]),np.uint8).reshape(-1,9,9,9,3)/255.

def grid(n):
    return np.indices((n,n,n))[::-1].reshape(3,-1).T

def basis(x):
    return np.maximum(0,1-np.abs(np.clip(x*32-.5,0,31)[...,None]-np.arange(32)))

def fit(x,y,test, *, parameters=False):
    # Two fixed stage orderings. Alternate least squares on training grid.
    a=np.linalg.lstsq(x,y,rcond=None)[0]
    best=(np.inf,None)
    for pre in (True,False):
        m=a.copy()
        for _ in range(6):
            phi=basis(x@m if pre else x)
            design=phi if pre else np.einsum('nik,ij->njk',phi,m)
            smooth=np.diff(np.eye(32),n=2,axis=0)
            p=design.reshape(-1,32)
            curve=np.linalg.solve(p.T@p+3*smooth.T@smooth+1e-5*np.eye(32),p.T@y.ravel())
            curve=np.rint(np.clip(np.maximum.accumulate(curve),0,1)*4095)/4095
            if pre:
                inv=np.interp(y,curve,(np.arange(32)+.5)/32)
                m=np.linalg.lstsq(x,inv,rcond=None)[0]
            else:
                m=np.linalg.lstsq(phi@curve,y,rcond=None)[0]
            m=np.round(np.clip(m,-1.99,1.99)*2048)/2048
            def predict(v):
                return np.clip(basis(v@m)@curve if pre else (basis(v)@curve)@m,0,1)
            error=np.mean((predict(x)-y)**2)
            if error<best[0]:best=(error,predict(test),pre,m.copy(),curve.copy())
    return best[2:] if parameters else best[1]

if __name__=='__main__':
    x=grid(9)/8
    test=(grid(8)+.5)/8
    results=[]
    for i,lut in enumerate(tables()):
        target=sum(lut[r:r+8,g:g+8,b:b+8] for r,g,b in grid(2)).reshape(-1,3)/8
        out=fit(x,lut.reshape(-1,3),test)
        assert np.isfinite(out).all()
        results.append([np.abs(q-target).mean()*255 for q in (test,out)])
    raw,fit_error=np.array(results).T
    print(len(results),'built-ins, 729 training points, 512 held-out cell centers each')
    print('Mean absolute channel error (8-bit) ungraded %.3f, model %.3f, worst preset %.3f'%(raw.mean(),fit_error.mean(),fit_error.max()))
    print('Better than ungraded',int((fit_error<raw).sum()),'of',len(results))
    print('M-Film errors',np.round(fit_error[:8],2))
