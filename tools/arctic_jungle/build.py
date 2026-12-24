from scene import *
def assemble(newimg,al):
    """one picture for every tile, taken from the place it was painted for (or the place it is used most)"""
    pos={}
    for y in range(H):
        for x in range(Wt): pos.setdefault(int(M[y,x]&1023),[]).append((y,x))
    T3={};A3={}
    for c,ps in pos.items():
        if c==0: continue
        if c in P: q=P[c]
        else:
            pal=[int(M[p]>>10&7) for p in ps]; best=max(set(pal),key=pal.count); ps=[p for p,b in zip(ps,pal) if b==best]
            d=[p for p in ps if done[p[0]*8+4,p[1]*8+4]]; ps2=d or ps
            # the look most of its places agree on
            S=[]
            for y,x in ps2[:40]:
                t=newimg[y*8:y*8+8,x*8:x*8+8]; e=M[y,x]
                if e&0x4000:t=t[:,::-1]
                if e&0x8000:t=t[::-1]
                S.append(t)
            S=np.array(S); q=ps2[int(((S-S.mean(0))**2).sum((1,2,3)).argmin())]
        y,x=q; t=newimg[y*8:y*8+8,x*8:x*8+8]; a=al[y*8:y*8+8,x*8:x*8+8]; e=M[y,x]
        if e&0x4000:t,a=t[:,::-1],a[:,::-1]
        if e&0x8000:t,a=t[::-1],a[::-1]
        t=t.copy();a=a.copy()>.5
        o_=cache[c]>0
        if o_.mean()>.6 and c not in P: h_=o_&~a; t[h_]=[24,30,52]; a|=h_                 # solid tiles stay solid
        T3[c]=t;A3[c]=a
    return T3,A3
def show(T3,A3,M,bg=(60,60,90)):
    h,w=M.shape; o=np.zeros((h*8,w*8,3)); o[:]=bg
    for y in range(h):
        for x in range(w):
            e=int(M[y,x]); c=e&1023
            if c==0: continue
            t,a=T3[c],A3[c]
            if e&0x4000:t,a=t[:,::-1],a[:,::-1]
            if e&0x8000:t,a=t[::-1],a[::-1]
            b=o[y*8:y*8+8,x*8:x*8+8]; b[a]=t[a]
    return o
if __name__=='__main__':
    T3,A3=assemble(new,alpha); v=show(T3,A3,M).clip(0,255).astype(np.uint8); Image.fromarray(v).save('newlevel.png')
    np.savez('tiles.npz',k=np.array(sorted(T3)),t=np.array([T3[k] for k in sorted(T3)]),a=np.array([A3[k] for k in sorted(T3)]))
    s=v[30:480,0:900]; q=v[60:510,4400:5300]; Image.fromarray(np.vstack([s,q])).resize((1800,1800),0).save('t.png')
