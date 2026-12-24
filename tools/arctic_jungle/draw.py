from lev import *
def draw(M,vr,cb,rgb,bg=(60,60,90)):
    H,Wd=M.shape; out=np.zeros((H*8,Wd*8,3),np.uint8); out[:]=bg; cache={}
    for y in range(H):
        for x in range(Wd):
            e=int(M[y,x]); t=e&1023
            if t not in cache: cache[t]=tile4(vr,cb,t)
            p=cache[t]
            if e&0x4000:p=p[:,::-1]
            if e&0x8000:p=p[::-1]
            c=rgb[(e>>10&7)*16+p]; m=p>0; out[y*8:y*8+8,x*8:x*8+8][m]=c[m]
    return out
if __name__=='__main__':
    M=np.load('M.npy')
    o=[draw(M[:,:200],vr,cb,rgb) for cb in (0x0,0x1000,0x2000,0x3000,0x4000,0x5000)]
    for k,a in enumerate(o): Image.fromarray(a[:,:1000]).save(f'b{k}.png')
    Image.fromarray(np.vstack([a[256:,:1000] for a in o])).save('t.png')
