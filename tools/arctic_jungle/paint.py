from sprites import *
import lev
from draw import draw
from lev import vr,cg,rgb,tile4
from scipy.ndimage import gaussian_filter,label,binary_dilation,find_objects
M=np.load('M.npy')[:,:672]; B2=np.load('B2.npy'); CB=0x3000
H,Wt=M.shape; Hp,Wp=H*8,Wt*8
idx=np.zeros((Hp,Wp),int); 
cache={int(t):tile4(vr,CB,int(t)) for t in np.unique(M&1023)}
for y in range(H):
    for x in range(Wt):
        e=int(M[y,x]); p=cache[e&1023]
        if e&0x4000:p=p[:,::-1]
        if e&0x8000:p=p[::-1]
        idx[y*8:y*8+8,x*8:x*8+8]=p
row=np.kron(M>>10&7,np.ones((8,8),int)); op=idx>0
orig=rgb[row*16+idx].astype(float); orig[~op]=0
lum=orig@[.3,.59,.11]
Y,X=np.mgrid[:Hp,:Wp]
def seamless(im,n):
    """n x n periodic texture from an image (already tiles) resized"""
    return np.asarray(Image.fromarray(im.astype(np.uint8)).resize((n,n),Image.LANCZOS),float)
def tex(name,n): return seamless(np.asarray(Image.open(D+name).convert('RGB')),n)
snow=tex('d260fa2d.png',64); snow=np.asarray(Image.open(D+'d260fa2d.png').convert('RGB').crop((0,0,64,64)).resize((32,32),Image.LANCZOS),float)
def wrapblend(t):                       # make a crop tile
    n=len(t); r=np.roll(t,(n//2,n//2),(0,1)); w=np.abs(np.arange(n)-n/2+.5)/(n/2); w=np.maximum(w[:,None],w[None]); w=np.clip((w-.55)/.45,0,1)[...,None]
    return t*(1-w)+r*w
snow=wrapblend(snow); ice=tex('bec9e668.png',32); 
T=lambda t:t[Y%len(t),X%len(t)]
def ramp(L,stops):
    a=np.array(stops,float); return np.stack([np.interp(L,a[:,0],a[:,k]) for k in (1,2,3)],-1)
new=np.zeros((Hp,Wp,3)); 
Ls=gaussian_filter(np.where(op,lum,0),1.0)/np.maximum(gaussian_filter(op.astype(float),1.0),.05)
# --- row 2/7 sand: snow; stone and rock: blue-grey stone with snow on it
sandy=(row==2)|((row==7)&(orig[...,0]>orig[...,1]))
snowT=T(snow); snowL=(snowT@[.3,.59,.11]); snowT=snowT*(1+ .9*(snowL-snowL.mean())[...,None]/snowL.mean())
stone=ramp(lum,[(0,14,16,30),(25,34,38,58),(55,74,84,112),(85,118,132,164),(115,168,184,212),(140,214,224,244),(170,240,245,255)])
k=np.clip((Ls-108)/34,0,1)[...,None]
new=np.where(sandy[...,None],stone*(1-k)+(snowT*.90+[24,28,30])*k,new)
# --- row 5: the wall below the path and the grey-green ferns
wall=(row==5)&op
rock=T(ice)
shard=ramp(lum,[(0,10,14,34),(22,34,44,78),(36,58,76,122),(55,96,124,172),(85,146,174,212),(110,196,216,240)])
sel=(np.clip((lum-26)/14,0,1))[...,None]
new=np.where(wall[...,None],(rock*.50+[2,4,16])*(1-sel)+shard*sel*.92,new)
# --- row 3: hedge
hedge=(row==3)&op
cold=ramp(lum,[(0,6,9,24),(14,12,18,44),(30,26,42,84),(55,58,92,146),(85,110,156,206),(120,184,216,244),(160,240,248,255)])
sel=(np.clip((lum-14)/12,0,1))[...,None]
new=np.where(hedge[...,None],(rock*.26+[2,4,14])*(1-sel)+cold*sel,new)
# --- row 6 brown ferns, 7 green, 4/1 trunks and red plants
frost=ramp(lum,[(0,10,14,32),(20,26,36,66),(45,76,96,142),(65,136,160,204),(85,196,214,242),(110,240,246,255)])
new=np.where(((row==6)&op)[...,None],frost,new)
new=np.where((((row==7)&~sandy)&op)[...,None],cold,new)
new=np.where(((row==1)&op)[...,None],cold*.8,new)
new=np.where(((row==4)&op)[...,None],cold*.85,new)
new=np.clip(new,0,255); alpha=op.astype(float)
base=new.copy(); basea=op.copy()
hedgefill=np.clip(rock*.26+[2,4,14],0,255); wallfill=np.clip(rock*.50+[2,4,16],0,255)
prio=np.zeros((Hp,Wp))                  # which pixels were painted by hand: their cells win
def stamp(rgb_,a_,x,y,clip=None,p=1.0):
    h,w=a_.shape; x,y=int(round(x)),int(round(y))
    X0,Y0=max(x,0),max(y,0); X1,Y1=min(x+w,Wp),min(y+h,Hp)
    if X1<=X0 or Y1<=Y0: return
    s=(slice(Y0,Y1),slice(X0,X1)); q=(slice(Y0-y,Y1-y),slice(X0-x,X1-x)); a=a_[q].copy()
    if clip is not None: a*=clip[s]
    a=a[...,None]; hard=(a>.45)
    new[s]=np.where(hard,np.where(a>0,rgb_[q],0),new[s]); alpha[s]=np.where(hard[...,0],1,alpha[s])
def cells(m):                           # the 8x8 tiles a mask touches
    c=m.reshape(H,8,Wt,8).any((1,3)); return np.kron(c,np.ones((8,8),bool))
nonblank=np.kron((M&1023)!=0,np.ones((8,8),bool))
def erase(m,fill=None):
    if fill is None: alpha[m]=0; new[m]=0
    else: new[m]=fill[m]; alpha[m]=1
# ============ trees
fir=comp(4); 
def firtree(w,h): return fit(fir,w,h,yaw=25,pitch=8,keep=False)
tall=[k for k in np.unique(PC) if 0]
def pine(w,h):
    """the tall bare pine with balls of snow: one trunk and everything around it"""
    k=117; q=CP[PC==k].reshape(-1,3); c=q.mean(0); cen=CP.mean(1); r=np.hypot(cen[:,0]-c[0],cen[:,2]-c[2])
    lo,hi=q[:,1].min(),q[:,1].max(); cc=np.zeros(PC.max()+1); 
    ids=[j for j in np.unique(PC[(r<2.7)&(cen[:,1]>lo)&(cen[:,1]<hi+1)]) if np.ptp(CP[PC==j].reshape(-1,3),axis=0).max()<8 and np.hypot(*(CP[PC==j].reshape(-1,3).mean(0)-c)[[0,2]])<2.6 and CP[PC==j].reshape(-1,3)[:,1].min()>lo-.2]
    return fit(pr_of(np.isin(PC,ids)),w,h,yaw=35,pitch=6,keep=False,amb=.62,dif=.6)
def tree(kind,cx,top,crown_bottom,base_y,wd,crownrect,trunkw=16):
    x0,x1=crownrect
    m=np.zeros((Hp,Wp),bool); m[top-6:crown_bottom,x0:x1]=True; m&=nonblank&((row==3)|(row==4)|(row==2)|(row==1)|(row==0)|(row==5))
    return m
