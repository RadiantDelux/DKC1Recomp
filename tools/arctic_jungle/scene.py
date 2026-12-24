from paint import *
import paint
C=np.kron(M&1023,np.ones((8,8),int))
# --- one background behind everything: ice rock below the path, darker rock behind the hedge
_r=(M>>10&7)[56:60,2:165]; pure=np.unique((M&1023)[56:60,2:165][_r==5])
pure=np.array([c for c in pure if ((M&1023)[44:60]==c).sum()>=12]); dark=op&(lum<20)&~sandy
wa=gaussian_filter((np.isin(C,pure)&(row==5)).astype(float),10); ha=gaussian_filter(((row==3)|(row==6)|(row==1)).astype(float)*(op&(lum<40)),10)
region=np.where(wa>ha,1.,0.)              # 1 wall, 0 hedge: one answer for every tile
_n=np.bincount(C.ravel(),minlength=1024); _s=np.bincount(C.ravel(),weights=region.ravel(),minlength=1024); _v=(_s/np.maximum(_n,1)>.5); _v[pure]=True
region=_v[C].astype(int)
hf=np.clip(rock*.36+[0,2,13],0,255); wf=np.clip(rock*.46+[1,3,15],0,255)
bgfill=np.where(region[...,None]==1,wf,hf)
soft=np.clip((20-lum)/8,0,1)[...,None]*dark[...,None]
new[:]=new*(1-soft)+bgfill*soft
P={}                                      # char -> forced position (ty,tx)
def force(m):
    ys,xs=np.nonzero(m.reshape(H,8,Wt,8).any((1,3))); mine={}
    for y,x in zip(ys,xs):                # used twice in one object: the lowest place decides (trunks are stacked tiles)
        c=int(M[y,x]&1023)
        if c and c not in P: mine[c]=(y,x)
    P.update(mine)
def bright(s,g=1.0,add=0,shadow=(40,60,110)):
    """more contrast, with blue in the shade: a sprite has few colours"""
    r,a=s; L=(r@[.3,.59,.11])/255; k=np.clip((L-.35)/.45,0,1)[...,None]; sat=(r.max(-1)-r.min(-1))[...,None]>38
    cold=np.array(shadow)*(1-k)+np.array([250,253,255])*k*1.0
    return np.clip(np.where(sat,r*1.05,r*.35+cold*.65)*g+add,0,255),a
trunkT=np.asarray(Image.open(D+'10ae9d30.png').convert('RGB'),float)
def trunk(w,h,snowbase=True):
    t=np.asarray(Image.fromarray((trunkT[:44]).astype(np.uint8)).resize((w,max(h,8)*1),Image.LANCZOS),float)[:h]
    x=(np.arange(w)+.5)/w*2-1; sh=np.clip(.55+.55*np.sqrt(np.clip(1-(x+.25)**2,0,1)),0,1.15); t=np.repeat(t.mean(0,keepdims=True)*.4+t[h//2:h//2+1]*.6,h,0)*sh[None,:,None]*[.80,.74,.74]
    if snowbase:
        k=np.clip((np.arange(h)-(h-7))/6,0,1)[:,None,None]; t=t*(1-k)+np.array([222,232,248])*k
    return t,np.ones((h,w))
def treezone(x0,x1,y0,y1,cx,yb,tw):
    m=np.zeros((Hp,Wp),bool); m[y0:y1,x0:x1]=(row[y0:y1,x0:x1]==3)|(lum[y0:y1,x0:x1]<200)
    t=np.zeros_like(m); t[y1:yb,cx-tw-4:cx+tw+4]=(row==4)[y1:yb,cx-tw-4:cx+tw+4]; t[y1:yb,cx-tw:cx+tw]|=(orig[y1:yb,cx-tw:cx+tw,0]>orig[y1:yb,cx-tw:cx+tw,1]*1.05)
    return (m|t)&op
nb=nonblank
def dotree(kind,cx,top,cb,yb,x0,x1,tcx):
    m=treezone(x0,x1,top-2,cb,tcx,yb,11); low=m&(Y>=cb)
    sky=m&~low; erase(sky); 
    # behind the trunk: rock where the hedge is, sky above it
    hl=np.zeros_like(m); hl[:]=False; erase(low&~cells(op&~m&(lum<30)&(Y>=cb)),None); erase(low&cells(op&~m&(lum<30)&(Y>=cb)),bgfill)
    s=trunk(13 if kind=='fir' else 10,yb-cb+(20 if kind=='fir' else 22),False); clip=(cells(m|(nb&(Y>=top-6)&(Y<cb)&(X>=x0)&(X<x1)))).astype(float)
    stamp(s[0],s[1],tcx-s[1].shape[1]//2,cb-(20 if kind=='fir' else 22),clip)
    r=_f if kind=='fir' else _p
    full=clip
    if kind=='fir': clip=clip*~((Y>=cb-18)&(X>=336)&(X<344))
    if kind=='pine': clip=clip*((Y<top+64)|(abs(X-tcx)<9))
    stamp(r[0],r[1],cx-r[1].shape[1]//2,top-(1 if kind=='fir' else 3),clip); force(full>0)
def symm(s):
    r,a=s; w=a.shape[1]; h2=w//2; r=r.copy();a=a.copy(); r[:,w-h2:]=r[:,:h2][:,::-1]; a[:,w-h2:]=a[:,:h2][:,::-1]; return r,a
def tip(s,n=9):
    r,a=s; w=a.shape[1]; c=w//2
    for y in range(n):
        k=y//4; a[y]=0; a[y,c-k:c+k+1]=1; r[y,c-k:c+k+1]=[236,243,255]
    return r,a
firleaf=[p for p in fir if p[0]!='material_5.001']
def taper(s):
    r,a=s; h,w=a.shape; R0=np.zeros_like(r); A0=np.zeros_like(a)
    for y in range(h):
        k=.70+.30*y/h; x=np.round((np.arange(w)-w/2+.5)/k+w/2-.5).astype(int); ok=(x>=0)&(x<w); R0[y,ok]=r[y,x[ok]]; A0[y,ok]=a[y,x[ok]]
    return R0,A0
_f=tip(symm(taper(bright(fit(firleaf,71,74,yaw=22,pitch=9,keep=False,light=(-.1,.85,.35),amb=.30,dif=.72))))); _q=pine(72,82); _L=_q[0].mean(-1,keepdims=True); _w=(_q[0][...,:1]-_q[0][...,2:])>14; _p=(np.where(_w,np.clip(_q[0]*[.90,.82,.82],0,255),np.clip(150+(_L-105)*2.0+[-14,0,18],96,252)),_q[1]); _p=(_p[0][:76],_p[1][:76])
def firtree73(): return _f
dotree('pine',577,153,240,264,543,618,572)
dotree('fir',340,134,210,263,303,378,340)
# the pair: the fir stands behind the pine
m=treezone(158,266,148,232,188,264,11)|treezone(158,266,148,232,228,250,11)
erase(m&(Y<232)); low=m&(Y>=232); hh=cells(op&~m&(lum<30)&(Y>=232)); erase(low&~hh); erase(low&hh,bgfill)
clip=cells(m|(nb&(Y>=144)&(Y<232)&(X>=158)&(X<266))).astype(float)
s=trunk(13,62,False); stamp(s[0],s[1],228-6,206,clip); s=trunk(13,60,False); stamp(s[0],s[1],228-6,206,clip); r=_f; stamp(r[0],r[1],228-35,149,clip*~((Y>=208)&(X>=224)&(X<232)))
s=trunk(10,52,False); stamp(s[0],s[1],188-5,212,clip); r=_p; stamp(r[0],r[1],193-36,150,clip*((Y<217)|(abs(X-188)<9))); force(clip>0)
# where two palms touch: nothing is left there
_z=np.zeros((Hp,Wp),bool); _z[84:140,1020:1036]=True; _z&=nb&(row==3)&~np.isin(C,list(P)); _z=cells(_z); erase(_z); force(_z)
# ============ plants
green=op&((row==3)|(row==7))&(orig[...,1]>orig[...,0]*1.5)&(lum>40)&~np.isin(C,pure)
treem=np.zeros_like(op); 
slab=[comp(k) for k in (790,981,925,929)]; short=comp(668); pil=comp(788)
def rockcap(s):
    r,a=s; L=r@[.3,.59,.11]; k=np.clip((L-95)/60,0,1)[...,None]; side=np.clip(r*1.05*[.80,.95,1.25]+[4,10,26],0,255); top=np.clip(172+(L[...,None]-150)*.9+[-12,2,24],120,255); top=np.minimum(top,[244,250,255])
    return side*(1-k)+top*k,a
def pillars(w,h):
    out=np.zeros((h,w,3)); a=np.zeros((h,w))
    for fx,fw,fh,yaw in ((.02,.40,.70,5),(.60,.38,.62,40),(.26,.48,1.0,22)):
        ww,hh=int(w*fw),int(h*fh); r,al=fit(pil,ww,hh,yaw=yaw,pitch=22,keep=False,amb=.55,dif=.75); L=(r@[.3,.59,.11])[...,None]
        r=np.clip(r*1.15+[0,6,18],0,255); top=(np.arange(hh)<max(3,hh*.16))[:,None,None]; r=np.where(top,r*.3+np.array([236,244,255])*.7,r)
        x,y=int(w*fx),h-hh; q=al>.45; out[y:y+hh,x:x+ww][q]=r[q]; a[y:y+hh,x:x+ww][q]=1
    return out,a
def comps_of(m,amin):
    lab,n=label(m,np.ones((3,3))); sl=find_objects(lab); out=[]
    for i,s in enumerate(sl):
        c=lab[s]==i+1
        if c.sum()>=amin: out.append((s[1].start,s[0].start,s[1].stop,s[0].stop,s,c))
    return out
done=np.zeros((Hp,Wp),bool)
crownchars=set(P); tc=np.isin(C,list(P))
def isTree(s,c): 
    k=np.unique(C[s][c]); return np.mean([int(q) in crownchars for q in k])>.4
rng=np.random.default_rng(3); stats={}
def wanted(kind,s,c,x0,y0,x1,y1):
    if isTree(s,c): return False
    if kind=='green' and (x1-x0<20 or y1-y0<9 or (lum[s][c]>66).sum()<130 or (x1-x0>150) or c.mean()<.42): return False
    return not (kind=='dark' and c.sum()<420)
def plant(kind,m,amin):
    L=[q for q in comps_of(m,amin) if wanted(kind,q[4],q[5],*q[:4])]; Sm=np.zeros((Hp,Wp),bool)
    for q in L: Sm[q[4]]|=q[5]
    n=Sm.reshape(H,8,Wt,8).sum((1,3))>=2; k=(M&1023); own=np.bincount(k[n],minlength=1024)/np.maximum(np.bincount(k.ravel(),minlength=1024),1)
    ownp=own[C]>.7
    for x0,y0,x1,y1,s,c in L:
        w,h=x1-x0,y1-y0; mm=np.zeros((Hp,Wp),bool); mm[s]=c; core=mm; mm=binary_dilation(mm,iterations=4 if kind=='green' else 1)&op&~sandy&((row==1)|(row==3)|(row==7))&~tc&ownp
        if kind!='green': mm[max(y0-6,0):y1+6,max(x0-8,0):x1+8]|=(op&(row==1)&~tc&ownp)[max(y0-6,0):y1+6,max(x0-8,0):x1+8]
        stats[kind]=stats.get(kind,0)+1
        box=(slice(max(y0-2,0),y1+2),slice(max(x0-2,0),x1+2)); er=np.zeros_like(mm); er[box]=mm[box]
        nearsky=cells(~op)&er; erase(er,bgfill); erase(nearsky&(gaussian_filter((~op).astype(float),3)>.35))
        cnt=core.reshape(H,8,Wt,8).sum((1,3)); clip=np.kron(cnt>=(2 if kind=='green' else 2),np.ones((8,8))).astype(float); clip*=nonblank&(~np.isin(C,pure))&~tc&ownp
        if kind=='green':
            nx,ny=max(1,round(w/30)),max(1,round(h/22)); cw,chh=w/nx,h/ny; j=0
            for iy in range(ny):
                for ix in range(nx):
                    a0,b0=int(ix*cw),int(iy*chh)
                    if c[b0:int(b0+chh),a0:int(a0+cw)].mean()<.30: continue
                    r=rockcap(fit(slab[(ix+iy*2)%4],int(cw),int(chh+1),yaw=18+22*((ix+iy)%3),pitch=20,keep=False,amb=.42,dif=.7)); stamp(r[0],r[1],x0+a0,y0+b0,clip)
        elif kind=='dark': r=bright(fit(short,w+2,h+4,yaw=15,pitch=8,keep=False)); stamp(r[0],r[1],x0-1,y0-3,clip)
        else: r=pillars(w,h+2); stamp(r[0],r[1],x0,y0-1,clip)
        done[clip>0]=True
plant('green',green,170)
red=op&(row==1)&(orig[...,0]>orig[...,1]*1.8)&(lum>16)
for x0,y0,x1,y1,s,c in comps_of(red,150):
    pass
bl=gaussian_filter(np.where(red,lum,0),8)/np.maximum(gaussian_filter(red.astype(float),8),.05)
plant('light',red&(bl>62),150); plant('dark',red&(bl<=62),150); print(stats)
# ============ hut -> stone tower, standing on the old platform
_k=M&1023; _o=np.bincount(_k[:,9:].ravel(),minlength=1024)==0; hut=op&(X<64)&(Y>=40)&(Y<162)&_o[C]
keepf=np.zeros_like(op)
erase(hut); clip=(cells(hut)&(Y<164)).astype(float)
tw=fit(comp(829),70,122,yaw=-20,pitch=6,keep=False,amb=.62,dif=.62); r=np.clip(tw[0]*[1.0,1.06,1.2],0,255); stamp(r,tw[1],-12,42,clip); force(clip>0)
