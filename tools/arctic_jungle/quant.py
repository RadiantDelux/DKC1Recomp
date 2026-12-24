from build import *
from scipy.cluster.vq import kmeans2
T3,A3=assemble(new,alpha)
usepal={}; cnt=np.zeros(1024)
for c,p in zip((M&1023).ravel(),(M>>10&7).ravel()): usepal.setdefault(int(c),{}); usepal[int(c)][int(p)]=usepal[int(c)].get(int(p),0)+1
main={c:max(d,key=d.get) for c,d in usepal.items()}
PAL=np.zeros((8,16,3)); rng=np.random.default_rng(1)
to5=lambda v:np.clip(np.round(v*31/255),0,31)
for r in range(1,8):
    X_=[];Wg=[]
    for c,p in main.items():
        if c and p==r and A3[c].any(): px=T3[c][A3[c]]; X_.append(px); Wg.append(np.full(len(px),min(usepal[c][p],60)**.5))
    X_=np.concatenate(X_); Wg=np.concatenate(Wg); q=X_[rng.choice(len(X_),24000,p=Wg/Wg.sum())]
    best=None
    for s in range(3):
        ce,l=kmeans2(q,15,iter=40,minit='++',seed=s); e=((q-ce[l])**2).sum()
        if best is None or e<best[0]: best=(e,ce)
    ce=best[1]; ce=ce[np.argsort(ce@[.3,.59,.11])]; PAL[r,1:]=to5(ce); print('row',r,'error',round((best[0]/len(q))**.5,1),PAL[r,1:].astype(int).tolist())
# some tiles are used with two colour rows: line the rows up, so that the same number is a similar colour in both
from scipy.optimize import linear_sum_assignment
hist=np.zeros(16)
for c,d in usepal.items():
    if c and len(d)>1 and {3,5}<=set(d):
        px=T3[c][A3[c]]; hist+=np.bincount(((px[:,None]-PAL[5][None,1:]*255/31)**2).sum(-1).argmin(1)+1,minlength=16)
co=((PAL[5][1:,None]-PAL[3][None,1:])**2).sum(-1)*(hist[1:,None]+1); a_,b_=linear_sum_assignment(co); PAL[3,1:]=PAL[3,1:][b_]
IDX={}
bay=np.array([[0,2],[3,1]])/4-.375
dith=np.kron(np.ones((4,4)),bay)[...,None]*9
for c in T3:
    pal=PAL[main[c]]*255/31; t=T3[c]+dith; d=((t[:,:,None]-pal[None,None,1:])**2*[.3,.59,.11]).sum(-1); IDX[c]=np.where(A3[c],d.argmin(-1)+1,0)
def words4(ix):
    w=[]
    for hi in (0,2):
        for y in range(8):
            a=b=0
            for x in range(8): a|=((ix[y,x]>>hi)&1)<<(7-x); b|=((ix[y,x]>>(hi+1))&1)<<(7-x)
            w.append(int(a|b<<8))
    return w
# ---- far background: 32 x 40 strip, 3 colours (chars 1..18, two bit planes); drawn as distant snowy firs in front of hills
strip=np.zeros((48,32),int); yy,xx=np.mgrid[:48,:32]
hill=15+2.6*np.sin(xx*2*np.pi/32)+1.2*np.sin(xx*4*np.pi/32+1); strip[yy>=hill]=3
for cx,top,ht,w in ((5,5,21,4.6),(17,2,26,5.4),(27,8,18,4.0),(11,13,16,3.4),(22,16,16,3.4)):   # small firs with snow on the left
    for y in range(top,top+ht):
        f=(y-top)/ht; wd=w*(f*.75+.25*(((y-top)%5)/4))
        for x in range(32):
            dx=(x-cx+16)%32-16
            if abs(dx)<=wd: strip[y,x]=3 if ((y-top)%5==0 and dx<=0 and wd>1.2) else 2
strip[33:]=np.where((yy[33:]+xx[33:])%2==0,3,2); strip[37:]=2
fmap=np.array([[1,2,3,4],[5,6,7,8],[9,10,11,12],[13,13,13,13],[14,15,16,17],[18,0,0,0]])
FAR={}
for r in range(5):
    for k in range(4):
        c=int(fmap[r,k]); t=strip[r*8:r*8+8,k*8:k*8+8]
        if c not in FAR: FAR[c]=t
FAR[18]=np.zeros((8,8),int)
def words2(ix): return [int(sum(((ix[y,x]&1)<<(7-x))|(((ix[y,x]>>1)&1)<<(15-x)) for x in range(8))) for y in range(8)]
flake={0:[(3,3,3)],1:[(2,5,2),(6,1,1)],2:[(4,4,3),(4,3,2),(4,5,2),(3,4,2),(5,4,2)],3:[(1,2,1)],4:[(5,6,3),(5,5,2),(6,6,2)]}
SNOW={}
for k,c in enumerate(range(19,39)):
    t=np.zeros((8,8),int)
    for y,x,v in flake[k%5]: t[(y+k)%8,(x+k*3)%8]=v
    SNOW[c]=t
np.savez('out.npz',PAL=PAL,ids=np.array(sorted(IDX)),idx=np.array([IDX[c] for c in sorted(IDX)]),far=np.array([FAR[c] for c in range(1,19)]),snow=np.array([SNOW[c] for c in range(19,39)]))
nr=lev.vr.copy()
for c,ix in IDX.items(): nr[0x3000+c*16:0x3000+c*16+16]=words4(ix)
prgb=np.round(PAL.reshape(-1,3)*255/31).astype(np.uint8)
v=draw(M,nr,0x3000,prgb); Image.fromarray(v).save('q.png'); s=v[30:480,0:900]; q=v[60:510,700:1600]; Image.fromarray(np.vstack([s,q])).resize((1800,1800),0).save('t.png')
