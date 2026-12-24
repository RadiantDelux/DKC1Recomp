from draw import *
M=np.load('M.npy'); a=draw(M,vr,0x3000,rgb); Image.fromarray(a).save('level.png'); print(a.shape)
o=np.zeros((512*4+15,1400,3),np.uint8)
for k in range(4): s=a[:512,k*1400:k*1400+1400]; o[k*516:k*516+512,:s.shape[1]]=s
Image.fromarray(o).save('t.png')
