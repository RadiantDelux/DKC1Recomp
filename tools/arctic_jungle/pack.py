import numpy as np, lev
from quant import *
z=np.load('out.npz'); o=lev.vr; new_=o.copy()
for c,ix in zip(z['ids'],z['idx']): new_[0x3000+c*16:0x3000+c*16+16]=words4(ix)
for c,ix in zip(range(1,19),z['far']): new_[0x2000+c*8:0x2000+c*8+8]=words2(ix)
for c,ix in zip(range(19,39),z['snow']): new_[0x2000+c*8:0x2000+c*8+8]=words2(ix)
rng=np.random.default_rng(7); ids=[int(c) for c in z['ids']]
cand=[0x3000+c*16+int(k) for c in ids for k in range(16) if o[0x3000+c*16+k] and new_[0x3000+c*16+k] and o[0x3000+c*16+k]!=new_[0x3000+c*16+k]]
chk=sorted(int(v) for v in rng.choice(cand,24,replace=False))
def sig(v):
    h=7
    for a in chk: h=(h*33+int(v[a]))&0xffffffff
    return h
runs=[]; allc=sorted([0x3000+c*16 for c in ids])
s0=allc[0]; prev=s0
for a in allc[1:]+[None]:
    if a!=prev+16: runs.append((s0,prev+16)); s0=a
    prev=a
runs.append((0x2008,0x2000+39*8))
P=z['PAL'].astype(int); P[0,1]=[5,8,15];P[0,2]=[9,11,20];P[0,3]=[22,24,30];P[0,5]=[16,20,27];P[0,6]=[24,27,31];P[0,7]=[31,31,31]
with open('mod/arctic-jungle/art.lua','w') as f:
    f.write('-- Tiles and colours pre-rendered from the "Arctic Antics" stage model (ripped by WoodMane123).\nreturn {\n')
    f.write('  check = { '+', '.join(hex(a) for a in chk)+' },\n  before = 0x%x, after = 0x%x,\n'%(sig(o),sig(new_)))
    f.write('  colours = {\n'); 
    for r in range(8): f.write('    { '+', '.join('0x%06x'%(a<<16|b<<8|c) for a,b,c in P[r])+' },\n')
    f.write('  },\n  tiles = {\n')
    for a,b in runs: f.write('    { 0x%04x, "%s" },\n'%(a,''.join('%04x'%int(w) for w in new_[a:b])))
    f.write('  },\n}\n')
print(len(runs),sum(b-a for a,b in runs))
