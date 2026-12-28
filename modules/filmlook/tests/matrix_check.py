"""Model the matrix-only LCD approximation. Color space and range are estimates."""
from native_fit import tables,grid
import subprocess, tempfile
import numpy as np
from pathlib import Path

with tempfile.TemporaryDirectory() as d:
    binary=Path(d)/'matrix'
    subprocess.run(['cc','-O2','-fsanitize=undefined','-fsanitize-undefined-trap-on-error','-x','c','-I',str(Path(__file__).resolve().parents[1]),'-','-o',binary],check=True,input=b"""
#include <stdio.h>
#include "matrix.h"
int main(void){
    unsigned char table[729][3];
    for(unsigned i=0;i<BUILTINS;i++){
        struct lut l={9,table};
        if(i<STOCKS) l.rgb=stocks[i].rgb;
        else recipe_table(i-STOCKS,table);
        int16_t m[9];
        for(int w=-5;w<=5;w++) for(int s=-5;s<=5;s++) for(int a=0;a<=4;a++){
            fit_matrix(m,l,a*64,w,8*s,0,0);
            if(!w&&!s&&a==4) fwrite(m,sizeof(m),1,stdout);
        }
    }
}
""")
    matrices=np.frombuffer(subprocess.check_output([binary]),'<i2').reshape(-1,3,3)/2048
    rgb=(grid(8)+.5)/8
    Y=np.array([[.299,.587,.114],[-.169,-.331,.5],[.5,-.419,-.081]])
    errs=[]
    for m,t in zip(matrices,tables(),strict=True):
        goal=sum(t[z:z+8,y:y+8,x:x+8] for z,y,x in grid(2)).reshape(-1,3)/8
        approx=(rgb@Y.T@m.T@np.linalg.inv(Y).T).clip(0,1)
        errs.append(np.abs(approx-goal).mean()*255)
    assert len(matrices)==165
    for i in range(len(matrices)-15,len(matrices)):
        assert not np.any(np.all(matrices[:i]==matrices[i],axis=(1,2))), i
    print(len(matrices)*121*5,'preset/adjustment combinations, no undefined arithmetic detected')
    print('Estimated full-strength MAE on RGB midpoints %.2f/255, worst preset %.2f/255'%(np.mean(errs),max(errs)))
    print('Unique default matrices',len(np.unique(matrices,axis=0)))
    print('M-Film estimated errors',np.round(errs[:8],2))
