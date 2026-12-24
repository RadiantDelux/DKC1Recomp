import numpy as np,pickle
D='src/Arctic Antics/Model/'
mt={};cur=None
for l in open(D+'arctic.mtl'):
    a=l.split()
    if a and a[0]=='newmtl':cur=a[1]
    if a and a[0]=='map_Kd':mt[cur]=a[-1]
V=[];VT=[];F={};m=None;C=[]
for l in open(D+'arctic.obj'):
    if l[:2]=='v ': a=l.split()[1:]; V.append(a[:3]); C.append(a[3:6] if len(a)>=6 else (1,1,1))
    elif l[:3]=='vt ': VT.append(l.split()[1:3])
    elif l[:7]=='usemtl ': m=l.split()[1]
    elif l[:2]=='f ':
        q=[x.split('/') for x in l.split()[1:]]
        q=[(int(x[0])-1,int(x[1])-1 if len(x)>1 and x[1] else 0) for x in q]
        for k in range(1,len(q)-1): F.setdefault(m,[]).append((q[0],q[k],q[k+1]))
V=np.array(V,float);VT=np.array(VT,float);C=np.array(C,float);F={k:np.array(v) for k,v in F.items()}
np.savez('mesh.npz',V=V,VT=VT,C=C,**{'F_'+k:v for k,v in F.items()}); pickle.dump(mt,open('mt.pkl','wb'))
print(V.min(0),V.max(0),C.min(0),C.max(0)); 
for k,v in F.items(): P=V[v[:,:,0]].reshape(-1,3); print(k,mt.get(k),len(v),P.min(0).round(1),P.max(0).round(1),'uv',VT[v[:,:,1]].reshape(-1,2).min(0).round(1),VT[v[:,:,1]].reshape(-1,2).max(0).round(1))
