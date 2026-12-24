import sys,ctypes,types,pickle; sys.path.insert(0,'/home/claude/out/pack')
import numpy as np, build_skin as B
from PIL import Image
z=np.load('mesh.npz'); mt=pickle.load(open('mt.pkl','rb')); D='src/Arctic Antics/Model/'
V,VT=z['V'],z['VT']; F={k[2:]:z[k] for k in z.files if k.startswith('F_')}
TX={k:Image.open(D+mt[k]).convert('RGBA') for k in F}
def prims(skip=(),box=None):
    out=[]
    for k,f in F.items():
        if k in skip: continue
        P=V[f[:,:,0]]
        if box is not None:
            c=P.mean(1); m=((c>=box[0])&(c<=box[1])).all(1); f=f[m]; P=P[m]
        if len(f)==0: continue
        uv=VT[f[:,:,1]].reshape(-1,2)*[1,-1]+[0,1]
        out.append((k,P.reshape(-1,3),uv,np.asarray(TX[k],float)))
    return out
def render(pr,yaw,pitch,scale,centre,W,H,light=(-.35,.75,.55),amb=.62,dif=.5):
    """orthographic, with alpha cut-out; -> rgb, alpha, normal-lit"""
    R=B.rot('x',pitch)[:3,:3]@B.rot('y',yaw)[:3,:3]; L=np.array(light)/np.linalg.norm(light)
    img=np.zeros((H,W,3)); dep=np.full((H,W),-1e18); al=np.zeros((H,W),bool)
    lib=raster()
    for k,P,uv,t in pr:
        q=(P-centre)@R.T; x=W/2+q[:,0]*scale; y=H/2-q[:,1]*scale
        n=len(P)//3; a=lambda v:np.ascontiguousarray(v,np.float64); ptr=lambda v:v.ctypes.data_as(ctypes.c_void_p)
        A=[a(x),a(y),a(q),a(uv),a(t),a(L)]
        lib(n,ptr(A[0]),ptr(A[1]),ptr(A[2]),ptr(A[3]),ptr(A[4]),t.shape[0],t.shape[1],W,H,ptr(A[5]),ctypes.c_double(amb),ctypes.c_double(dif),ptr(img),ptr(dep),ptr(al))
    return img,al,dep
_l=None
def raster():
    global _l
    if _l: return _l
    import subprocess
    open('ra.c','w').write('''#include <math.h>
#include <stdint.h>
void ra(int n,double*sx,double*sy,double*q,double*uv,double*t,int th,int tw,int W,int H,double*L,double amb,double dif,double*img,double*dep,uint8_t*al){
for(int i=0;i<n;i++){int a=i*3,b=a+1,c=a+2;double x0=sx[a],x1=sx[b],x2=sx[c],y0=sy[a],y1=sy[b],y2=sy[c];
double den=(y1-y2)*(x0-x2)+(x2-x1)*(y0-y2); if(fabs(den)<1e-12)continue;
int X0=fmax(0,floor(fmin(x0,fmin(x1,x2)))),X1=fmin(W-1,ceil(fmax(x0,fmax(x1,x2)))),Y0=fmax(0,floor(fmin(y0,fmin(y1,y2)))),Y1=fmin(H-1,ceil(fmax(y0,fmax(y1,y2))));
double e[3],f[3],nn[3];for(int k=0;k<3;k++){e[k]=q[b*3+k]-q[a*3+k];f[k]=q[c*3+k]-q[a*3+k];}
nn[0]=e[1]*f[2]-e[2]*f[1];nn[1]=e[2]*f[0]-e[0]*f[2];nn[2]=e[0]*f[1]-e[1]*f[0];double l=sqrt(nn[0]*nn[0]+nn[1]*nn[1]+nn[2]*nn[2])+1e-15;double s=nn[2]<0?-1:1;
double d=s*(nn[0]*L[0]+nn[1]*L[1]+nn[2]*L[2])/l;double li=amb+dif*fmax(0,d);
for(int y=Y0;y<=Y1;y++)for(int x=X0;x<=X1;x++){double px=x+.5,py=y+.5;double u=((y1-y2)*(px-x2)+(x2-x1)*(py-y2))/den,v=((y2-y0)*(px-x2)+(x0-x2)*(py-y2))/den,w=1-u-v;
if(u<-1e-7||v<-1e-7||w<-1e-7)continue;double z=u*q[a*3+2]+v*q[b*3+2]+w*q[c*3+2];int o=y*W+x;if(z<=dep[o])continue;
double U=u*uv[a*2]+v*uv[b*2]+w*uv[c*2],Vv=u*uv[a*2+1]+v*uv[b*2+1]+w*uv[c*2+1];U=(U-floor(U))*tw-.5;Vv=(Vv-floor(Vv))*th-.5;
int i0=floor(U),j0=floor(Vv);double fu=U-i0,fv=Vv-j0;double col[4]={0,0,0,0};
for(int jj=0;jj<2;jj++)for(int ii=0;ii<2;ii++){double ww=(ii?fu:1-fu)*(jj?fv:1-fv);int uu=((i0+ii)%tw+tw)%tw,vv=((j0+jj)%th+th)%th;for(int k=0;k<4;k++)col[k]+=ww*t[(vv*tw+uu)*4+k];}
if(col[3]<128)continue;dep[o]=z;al[o]=1;for(int k=0;k<3;k++)img[o*3+k]=fmin(255,col[k]*li);}}}''')
    subprocess.run('gcc -O3 -march=native -ffast-math -shared -fPIC ra.c -o ra.so -lm',shell=True,check=True); _l=ctypes.CDLL('./ra.so').ra; return _l
