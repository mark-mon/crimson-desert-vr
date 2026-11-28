# CPU port of recon_shader.inc (Forward + Resolve) checked against a ray-traced ground truth eye.
import numpy as np
from PIL import Image
W,H=320,240; near=0.1
def scene(o, d):
    # wall at z=-10 (checker), box: x in [-0.5,0.5], y in [-0.5,0.5], z in [-2.2,-1.8] (front face z=-1.8)
    t_wall=(-10-o[2])/d[...,2]
    col=np.zeros(d.shape); dist=t_wall.copy()
    p=o+d*t_wall[...,None]
    chk=((np.floor(p[...,0]*1.0)+np.floor(p[...,1]*1.0))%2)
    col[...,0]=0.2+0.6*chk; col[...,1]=0.3; col[...,2]=0.8-0.5*chk
    t_box=(-1.8-o[2])/d[...,2]; pb=o+d*t_box[...,None]
    hit=(abs(pb[...,0])<0.5)&(abs(pb[...,1])<0.5)&(t_box>0)
    col[hit]=[1.0,0.85,0.1]; dist[hit]=t_box[hit]
    return col, dist
def render(o, tan, w, h):
    u=(np.arange(w)+0.5)/w; v=(np.arange(h)+0.5)/h
    X=tan[0]+(tan[1]-tan[0])*u[None,:]; Y=tan[2]+(tan[3]-tan[2])*v[:,None]
    d=np.stack(np.broadcast_arrays(X,Y,-np.ones_like(X*Y)),-1)
    col,t=scene(np.array(o),d)
    z=t*1.0  # d has z=-1 so t = view distance along -z
    return col, near/z
sTan=[-1.1,1.1,0.9,-0.9]
src,depth=render([0,0,0],sTan,W,H)
ipd=0.064
eyes=[dict(tan=[-1.2,0.9,0.8,-0.85],off=np.array([-ipd/2,0,0])), dict(tan=[-0.9,1.2,0.8,-0.85],off=np.array([ipd/2,0,0]))]
def touv(p,t): q=p[...,:2]/(-p[...,2:3]); return np.stack([(q[...,0]-t[0])/(t[1]-t[0]),(q[...,1]-t[2])/(t[3]-t[2])],-1)
def sample(img,uv):
    h,w,_=img.shape; x=np.clip((uv[...,0]*w).astype(int),0,w-1); y=np.clip((uv[...,1]*h).astype(int),0,h-1); return img[y,x]
out=[]
for e,E in enumerate(eyes):
    mw,mh=W,H
    # forward
    u=(np.arange(W)+0.5)/W; v=(np.arange(H)+0.5)/H
    z=near/depth
    X=(sTan[0]+(sTan[1]-sTan[0])*u[None,:])*z; Y=(sTan[2]+(sTan[3]-sTan[2])*v[:,None])*z
    ps=np.stack([X,Y,-z],-1)
    pe=ps-E['off']
    t=touv(pe,E['tan']); ok=(t[...,0]>=0)&(t[...,0]<1)&(t[...,1]>=0)&(t[...,1]<1)&(pe[...,2]<-0.001)
    key=np.zeros((mh,mw)); kk=near/(-pe[...,2])
    ax=(t[...,0]*mw).astype(int); ay=(t[...,1]*mh).astype(int)
    np.maximum.at(key,(ay[ok],ax[ok]),kk[ok])
    fr=t[...,0]*mw-ax; nx=np.where(fr>=0.5,np.minimum(ax+1,mw-1),np.maximum(ax-1,0))
    np.maximum.at(key,(ay[ok],nx[ok]),kk[ok])
    # resolve (seen + 3x3 crack + simple gap)
    img=np.zeros((mh,mw,3)); kind=np.zeros((mh,mw),int)
    for y in range(mh):
        for x in range(mw):
            k=key[y,x]
            if k==0:
                nb=key[max(0,y-1):y+2,max(0,x-1):x+2]; nz=nb[nb>0]
                if len(nz)>=5: k=nz.min(); kind[y,x]=1
            uvp=np.array([(x+0.5)/mw,(y+0.5)/mh])
            ray=np.array([E['tan'][0]+(E['tan'][1]-E['tan'][0])*uvp[0], E['tan'][2]+(E['tan'][3]-E['tan'][2])*uvp[1], -1])
            if k>0:
                zz=near/k; q=ray*zz; p=q+E['off']; s=touv(p,sTan); img[y,x]=sample(src,s)
            else:
                kl=kr=0;dl=dr=0
                for i in range(1,40):
                    if kl==0 and x-i>=0 and key[y,x-i]>0: kl=key[y,x-i];dl=i
                    if kr==0 and x+i<mw and key[y,x+i]>0: kr=key[y,x+i];dr=i
                if kl or kr:
                    if kl and kr: d,kb,db=(-1,kl,dl) if kl<=kr else (1,kr,dr)
                    elif kl: d,kb,db=-1,kl,dl
                    else: d,kb,db=1,kr,dr
                    c=x+d*(db+1); c=min(max(c,0),mw-1); kc=key[y,c] or kb
                    uvc=np.array([(c+0.5)/mw,(y+0.5)/mh]); rc=np.array([E['tan'][0]+(E['tan'][1]-E['tan'][0])*uvc[0],E['tan'][2]+(E['tan'][3]-E['tan'][2])*uvc[1],-1])
                    img[y,x]=sample(src,touv(rc*(near/kc)+E['off'],sTan)); kind[y,x]=2
                else: kind[y,x]=3
    gt,_=render(E['off'],E['tan'],mw,mh)
    err=np.abs(img-gt).mean(-1)
    print('eye',e,'mean abs err %.4f'%err.mean(),'px >0.1: %.2f%%'%(100*(err>0.1).mean()),'gap %.2f%% crack %.2f%% none %.2f%%'%(100*(kind==2).mean(),100*(kind==1).mean(),100*(kind==3).mean()))
    out.append(np.concatenate([gt,img],1))
Image.fromarray((np.clip(np.concatenate(out,0),0,1)*255).astype(np.uint8)).save('reconsim.png')
