from r3 import *
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
allP=[];allM=[];allI=[]
for k,f in F.items():
    allP.append(V[f[:,:,0]]);allM+= [k]*len(f);allI+=list(range(len(f)))
P=np.concatenate(allP); allM=np.array(allM); allI=np.array(allI)
# drop duplicates
_,inv=np.unique(np.round(P.reshape(-1,3)*100).astype(int),axis=0,return_inverse=True); T=inv.ravel().reshape(-1,3); n=T.max()+1
key=np.sort(T,1); _,first=np.unique(key,axis=0,return_index=True); print('unique tris',len(first),'of',len(T))
T=T[first];P=P[first];allM=allM[first];allI=allI[first]
_,lab=connected_components(coo_matrix((np.ones(len(T)*2),(np.r_[T[:,0],T[:,1]],np.r_[T[:,1],T[:,2]])),shape=(n,n)),directed=False)
pc=lab[T[:,0]]; np.savez('comp.npz',P=P,M=allM,I=allI,pc=pc)
ids,cnt=np.unique(pc,return_counts=True); print(len(ids))
info=[]
for k,c in zip(ids,cnt):
    q=P[pc==k].reshape(-1,3); s=np.ptp(q,axis=0); info.append((k,c,s,q.mean(0),sorted(set(allM[pc==k]))))
sel=[i for i in info if i[1]>=30 and i[2].max()<14 and i[2].max()>.8]
# one of each kind (same count & size)
seen={}
for i in sel:
    kk=(i[1]//4,round(sorted([i[2][0],i[2][2]])[1],0),round(i[2][1],0),tuple(i[4])); seen.setdefault(kk,[]).append(i)
g=sorted(seen.values(),key=lambda v:-v[0][1]); print(len(g))
import pickle; pickle.dump(g,open('g.pkl','wb'))
S=180;N=9; g=g[:63]; o=Image.new('RGB',(N*S,((len(g)+N-1)//N)*S),(70,80,120))
from PIL import ImageDraw
d=ImageDraw.Draw(o)
for j,v in enumerate(g):
    k,c,s,cen,ms=v[0]; m=pc==k; pr=[]
    for mm in ms:
        mk=m&(allM==mm); f=F[mm][allI[mk]]; pr.append((mm,V[f[:,:,0]].reshape(-1,3),VT[f[:,:,1]].reshape(-1,2)*[1,-1]+[0,1],np.asarray(TX[mm],float)))
    q=P[m].reshape(-1,3); im,al,_=render(pr,20,15,150/max(np.linalg.norm(s[[0,2]]),s[1]*1.1),(q.min(0)+q.max(0))/2,S,S)
    b=np.array(o.crop((j%N*S,j//N*S,j%N*S+S,j//N*S+S))); b[al]=im[al]; o.paste(Image.fromarray(b.astype(np.uint8)),(j%N*S,j//N*S)); d.text((j%N*S+3,j//N*S+3),f'{k} n{len(v)} {c}t {s.round(1).tolist()}',fill=(255,255,0))
o.save('t.png')
