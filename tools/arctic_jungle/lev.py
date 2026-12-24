import numpy as np
from PIL import Image
R=np.frombuffer(open('/home/claude/build/dkc1.sfc','rb').read(),np.uint8)
def rom(b,a): i=((b&0x3f)<<16)|(a&0xffff); return int(R[i])|int(R[i+1])<<8
def load(fn='dump/jungle.log',tag=260):
    vr=np.zeros(0x8000,np.uint16);wr=np.zeros(0x10000,np.uint16);cg=None
    for l in open(fn,errors='ignore'):
        l=l.replace('[mod dumper] ','')
        if l.startswith(f'VR{tag} '): _,r,h=l.split(); vr[int(r)*512:int(r)*512+512]=np.frombuffer(bytes.fromhex(h),'>u2')
        if l.startswith(f'WR{tag} '): _,r,h=l.split(); wr[int(r)*256:int(r)*256+256]=np.frombuffer(bytes.fromhex(h),'>u2')
        if l.startswith(f'CG{tag} '): cg=np.array([[int(x) for x in q.split(',')] for q in l.split()[1].split(';')])
    return vr,wr,cg
vr,wr,cg=load()
W=lambda a:int(wr[a>>1]) if not a&1 else (int(wr[a>>1])>>8)|((int(wr[(a>>1)+1])&255)<<8)
rgb=np.round(cg*255/31).astype(np.uint8)
def tile4(vr,base,t):
    w=vr[(base+t*16+np.arange(16))&0x7fff]; o=np.zeros((8,8),np.uint8)
    for y in range(8):
        a,b=int(w[y]),int(w[y+8])
        for x in range(8):
            s=7-x; o[y,x]=(a>>s&1)|(a>>(s+8)&1)<<1|(b>>s&1)<<2|(b>>(s+8)&1)<<3
    return o
def tile2(vr,base,t):
    w=vr[(base+t*8+np.arange(8))&0x7fff]; o=np.zeros((8,8),np.uint8)
    for y in range(8):
        a=int(w[y])
        for x in range(8): s=7-x; o[y,x]=(a>>s&1)|(a>>(s+8)&1)<<1
    return o
if __name__=='__main__':
    print({k:hex(W(k)) for k in (0xd3,0xd5,0x1b11,0x1b13,0x88b,0x895,0x32,0x3e,0x1b23,0x1b25)})
    mb,db=W(0xd5)&255,W(0xd5)&255; base=W(0xd3); mt=W(0x1b11)
    # level map: columns of 16 cells
    ent={}
    cols=(5400+255)//32
    M=np.zeros((64,cols*4),int)
    cells=np.zeros((16,cols),int)
    for x in range(cols):
        for y in range(16):
            c=rom(mb,base+x*32+y*2); cells[y,x]=c
            for sy in range(4):
                for sx in range(4):
                    ux=3-sx if c&0x4000 else sx; uy=3-sy if c&0x8000 else sy
                    M[y*4+sy,x*4+sx]=rom(db,((c<<5)&0xffff)+mt+ux*2+uy*8)^(c&0xc000)
    np.save('M.npy',M); np.save('cells.npy',cells)
    ch=M&1023; print('cells',len(np.unique(cells&0x3fff)),'chars',len(np.unique(ch)),ch.min(),ch.max(),'char/pal pairs',len(np.unique(M&0x1fff)))
    for cb in (0x0,0x1000,0x2000,0x3000,0x4000,0x5000,0x6000,0x7000):
        print(hex(cb),sum(bool(tile4(vr,cb,int(t)).any()) for t in np.unique(ch)[:200]))
    print(hex(W(0x51a)))
