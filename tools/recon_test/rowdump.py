import numpy as np, json, sys
d=sys.argv[1]; e=int(sys.argv[2]); row=int(sys.argv[3]); x0,x1=int(sys.argv[4]),int(sys.argv[5])
m=json.load(open(d+'/meta.json')); w,h=m['ow'],m['oh']
o=np.fromfile(d+f'/f000/out{e}.bin',np.float32).reshape(h,w,4)[...,:3]; g=np.load(d+f'/f000/gt{e}.npy'); mk=np.load(d+f'/f000/mask{e}.npy')
k=np.fromfile(d+f'/f000/keymap{0}.bin',np.uint32).reshape(m['mh'],m['mw']) if e==0 else None
kr=int((row+0.5)*m['mh']/h)
for x in range(x0,x1):
    kk = k[kr, int((x+0.5)*m['mw']/w)].view(np.float32) if k is not None else 0
    print(x, mk[row,x], 'out', np.round(o[row,x],2), 'gt', np.round(g[row,x],2), 'z %.2f'%(0.1/kk) if kk>0 else '-')
