import sys, numpy as np, json
from PIL import Image
d, f, e, x0, y0, wc, hc, z = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), *map(int, sys.argv[4:9])
m = json.load(open(f'{d}/meta.json')); w, h = m['ow'], m['oh']
fd = f'{d}/f{f:03d}'
o = np.clip(np.fromfile(f'{fd}/out{e}.bin', np.float32).reshape(h, w, 4)[..., :3], 0, 1)
gt = np.load(f'{fd}/gt{e}.npy'); mk = np.load(f'{fd}/mask{e}.npy')
mc = np.zeros((h, w, 3)); mc[mk == 1] = [1, .5, 0]; mc[mk == 2] = [1, 0, 0]; mc[mk == 3] = [0, 0, 1]
c = lambda a: a[y0:y0+hc, x0:x0+wc]
img = np.concatenate([c(o), c(gt), c(mc*0.5+gt*0.5), np.clip(np.abs(c(o)-c(gt)).sum(-1,keepdims=True).repeat(3,-1)*3,0,1)], 1)
Image.fromarray((img*255).astype(np.uint8)).resize((img.shape[1]*z, img.shape[0]*z), Image.NEAREST).save(sys.argv[9])
for i,n in enumerate(['seen','dis','out','sky']):
    mm = mk==i
    if mm.sum(): 
        err=((o-gt)**2).sum(-1)[mm]; print(n, mm.sum(), 'mse', err.mean()/3, 'p99', np.percentile(err,99))
