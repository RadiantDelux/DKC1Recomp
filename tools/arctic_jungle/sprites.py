from r3 import *
z2=np.load('comp.npz'); CP,CM,CI,PC=z2['P'],z2['M'],z2['I'],z2['pc']
SS=4
def pr_of(mask):
    out=[]
    for mm in np.unique(CM[mask]):
        f=F[mm][CI[mask&(CM==mm)]]; out.append((mm,V[f[:,:,0]].reshape(-1,3).copy(),VT[f[:,:,1]].reshape(-1,2)*[1,-1]+[0,1],np.asarray(TX[mm],float)))
    return out
def comp(k): return pr_of(PC==k)
def fit(pr,w,h,yaw=20,pitch=12,keep=True,amb=.5,dif=.62,light=(-.45,.75,.5)):
    """render the parts so they fill a w x h picture (pixels); returns float rgb and alpha 0..1"""
    R=B.rot('x',pitch)[:3,:3]@B.rot('y',yaw)[:3,:3]; q=np.concatenate([p[1] for p in pr])@R.T; lo,hi=q.min(0),q.max(0)
    sx,sy=w/(hi[0]-lo[0]),h/(hi[1]-lo[1]); 
    if keep: sx=sy=min(sx,sy)
    c=(lo+hi)/2; S=np.diag([sx/sy,1,1]); pr2=[(k,((P@R.T-c)*[sx/sy,1,1]),uv,t) for k,P,uv,t in pr]
    im,al,_=render(pr2,0,0,sy*SS,np.zeros(3),w*SS,h*SS,light=light,amb=amb,dif=dif)
    a=al.astype(float); im=(im*a[...,None]).reshape(h,SS,w,SS,3).sum((1,3)); a=a.reshape(h,SS,w,SS).sum((1,3)); rgb=im/np.maximum(a,1)[...,None]
    return rgb,a/SS/SS
def tallpine():
    cen={}
    trunk=[k for k in np.unique(PC[CM=='material_5.001']) if np.ptp(CP[PC==k].reshape(-1,3)[:,1])>3 and set(CM[PC==k])=={'material_5.001'}]
    return trunk
if __name__=='__main__':
    from PIL import ImageDraw
    t=tallpine(); print(len(t)); 
    for k in t[:6]:
        q=CP[PC==k].reshape(-1,3); print(k,len(q)//3,q.min(0).round(1),q.max(0).round(1))
