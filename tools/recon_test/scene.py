"""Synthetic scene + CDVR recon constants (mirrors warp.cpp ReconBuild / recon_view.h) + metrics.
usage: scene.py gen <dir> <nframes> <mode new|old> [cant_deg] [scale]
       scene.py eval <dir> <nframes> <tag>
"""
import sys, os, struct, json
import numpy as np

NEAR = 0.1
IPD = 0.064
# Pimax Dream Air-like tangents (log): up, down, left(outer of left eye), right
TAN_U, TAN_D, TAN_O, TAN_I = 1.0, 1.0, 1.605, 0.918
EYE_PX_FULL = (3424, 2672)


def hash2(ix, iy):
    h = (ix * 73856093) ^ (iy * 19349663)
    h = (h ^ (h >> 13)) * 1274126177
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0


def tex_wall(u, v):
    iu, iv = np.floor(u / 0.08).astype(np.int64), np.floor(v / 0.08).astype(np.int64)
    n = hash2(iu, iv)
    chk = ((np.floor(u / 0.5) + np.floor(v / 0.5)) % 2)
    r = 0.25 + 0.35 * chk + 0.25 * n
    g = 0.30 + 0.2 * np.sin(u * 9.0) ** 2 + 0.2 * n
    b = 0.35 + 0.25 * np.sin(v * 7.0 + u) ** 2
    return np.stack([r, g, b], -1)


def tex_floor(u, v):
    iu, iv = np.floor(u / 0.05).astype(np.int64), np.floor(v / 0.05).astype(np.int64)
    n = hash2(iu, iv)
    lines = (np.abs(np.sin(u * 6.0)) < 0.08) | (np.abs(np.sin(v * 6.0)) < 0.08)
    c = np.stack([0.45 + 0.2 * n, 0.38 + 0.15 * n, 0.25 + 0.1 * n], -1)
    c[lines] = [0.15, 0.12, 0.1]
    return c


def trace(o, d):
    """o: (3,), d: (N,3) world dirs. returns color (N,3), t (N,), hit (N,) bool"""
    N = d.shape[0]
    t = np.full(N, np.inf)
    col = np.zeros((N, 3))
    def upd(tt, cc):
        m = (tt > 1e-4) & (tt < t)
        t[m] = tt[m]
        col[m] = cc[m] if cc.ndim == 2 else cc
    with np.errstate(divide='ignore', invalid='ignore'):
        # back wall z = -12, y < 4
        tt = (-12 - o[2]) / d[:, 2]
        p = o + d * tt[:, None]
        tt = np.where((p[:, 1] < 4.0) & (p[:, 1] > -1.6), tt, np.inf)
        upd(tt, tex_wall(p[:, 0], p[:, 1]))
        # floor y = -1.6
        tt = (-1.6 - o[1]) / d[:, 1]
        p = o + d * tt[:, None]
        tt = np.where((p[:, 2] > -12) & (p[:, 2] < 1), tt, np.inf)
        upd(tt, tex_floor(p[:, 0], p[:, 2]))
        # pillar box
        lo, hi = np.array([-0.25, -1.6, -1.6]), np.array([0.15, 1.2, -1.2])
        t1, t2 = (lo - o) / d, (hi - o) / d
        tmin = np.max(np.minimum(t1, t2), 1); tmax = np.min(np.maximum(t1, t2), 1)
        tt = np.where((tmax >= tmin) & (tmax > 0), tmin, np.inf)
        p = o + d * tt[:, None]
        pc = np.stack([0.85 + 0 * p[:, 0], 0.45 + 0.25 * (np.sin(p[:, 1] * 20) > 0), 0.15 + 0 * p[:, 0]], -1)
        upd(tt, pc)
        # thin pole (tests narrow object gaps)
        lo, hi = np.array([-1.05, -1.6, -2.55]), np.array([-1.0, 2.0, -2.5])
        t1, t2 = (lo - o) / d, (hi - o) / d
        tmin = np.max(np.minimum(t1, t2), 1); tmax = np.min(np.maximum(t1, t2), 1)
        tt = np.where((tmax >= tmin) & (tmax > 0), tmin, np.inf)
        upd(tt, np.array([0.9, 0.9, 0.95]))
        # near object (a held item ~0.6 m from the camera): wide gaps
        lo, hi = np.array([0.3, -0.75, -0.05]), np.array([0.42, -0.25, 0.05])
        t1, t2 = (lo - o) / d, (hi - o) / d
        tmin = np.max(np.minimum(t1, t2), 1); tmax = np.min(np.maximum(t1, t2), 1)
        tt = np.where((tmax >= tmin) & (tmax > 0), tmin, np.inf)
        p = o + d * tt[:, None]
        upd(tt, np.stack([0.55 + 0 * p[:, 0], 0.2 + 0.3 * (np.sin(p[:, 1] * 60) > 0), 0.6 + 0 * p[:, 0]], -1))
        # sphere
        c, r = np.array([0.9, 0.1, -3.0]), 0.45
        oc = o - c
        bq = (d * oc).sum(1); cq = (oc * oc).sum() - r * r; aq = (d * d).sum(1)
        disc = bq * bq - aq * cq
        tt = np.where(disc > 0, (-bq - np.sqrt(np.maximum(disc, 0))) / aq, np.inf)
        p = o + d * tt[:, None]
        sc = np.stack([0.2 + 0.3 * (np.sin(p[:, 0] * 30) > 0), 0.7 + 0 * p[:, 0], 0.3 + 0.4 * (np.sin(p[:, 1] * 25) > 0)], -1)
        upd(tt, sc)
    hit = np.isfinite(t)
    sky = np.stack([0.35 + 0.1 * d[:, 0] / np.linalg.norm(d, axis=1), 0.55 + 0.0 * d[:, 0], 0.85 + 0.1 * d[:, 1] / np.linalg.norm(d, axis=1)], -1)
    col[~hit] = sky[~hit]
    return col, t, hit


def rotY(deg):
    a = np.radians(deg)
    return np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]])


def render(pos, R, tan, w, h, ss=2):
    """camera at pos, rotation R (cam->world columns), tan = [-L, R, U, -D]; returns color (h,w,3), viewZ (h,w) (inf = sky)"""
    acc = np.zeros((h, w, 3))
    for sy in range(ss):
        for sx in range(ss):
            u = (np.arange(w) + (sx + 0.5) / ss) / w
            v = (np.arange(h) + (sy + 0.5) / ss) / h
            uu, vv = np.meshgrid(u, v)
            dc = np.stack([tan[0] + (tan[1] - tan[0]) * uu, tan[2] + (tan[3] - tan[2]) * vv, -np.ones_like(uu)], -1).reshape(-1, 3)
            dw = dc @ R.T
            c, t, hit = trace(pos, dw)
            acc += c.reshape(h, w, 3)
    acc /= ss * ss
    u = (np.arange(w) + 0.5) / w; v = (np.arange(h) + 0.5) / h
    uu, vv = np.meshgrid(u, v)
    dc = np.stack([tan[0] + (tan[1] - tan[0]) * uu, tan[2] + (tan[3] - tan[2]) * vv, -np.ones_like(uu)], -1).reshape(-1, 3)
    _, t, hit = trace(pos, dc @ R.T)
    z = np.where(hit, t, np.inf).reshape(h, w)   # view z = t (dir has z = -1 in camera space)
    return acc, z


def eye_size_view(t, cover):
    """recon_view.h EyeSizeView: t[e] = (up, down, left, right)"""
    wE = max(t[0][2] + t[0][3], t[1][2] + t[1][3])
    tO = max(t[0][2], t[1][3])
    hxEye = wE * 0.5
    hxFull = max(hxEye, tO * 1.0187)
    hx = hxEye + min(max(cover, 0), 1) * (hxFull - hxEye)
    hy = max(t[0][0], t[0][1], t[1][0], t[1][1])
    return hx, hy


def gen(dirn, nframes, mode, cant=0.0, scale=0.25, cover=0.5, motion=0.01, pillar_shift=0.0):
    t = [(TAN_U, TAN_D, TAN_O, TAN_I), (TAN_U, TAN_D, TAN_I, TAN_O)]
    eyePx = int(EYE_PX_FULL[0] * scale) & ~7
    eyePy = int(EYE_PX_FULL[1] * scale) & ~7
    wE = TAN_O + TAN_I
    d = EYE_PX_FULL[0] / wE * scale
    if mode == 'new':
        hx, hy = eye_size_view(t, cover)
    else:   # 1.3.1: symmetric max tangent x (1 + ReconCover 0.06)
        hx, hy = TAN_O * 1.06, max(TAN_U, TAN_D) * 1.06
    dw = int(round(2 * hx * d / 8)) * 8
    dh = int(round(2 * hy * d / 8)) * 8
    sTan = [-hx, hx, hy, -hy]
    eTan = [[-TAN_O, TAN_I, TAN_U, -TAN_D], [-TAN_I, TAN_O, TAN_U, -TAN_D]]
    srcX, srcY = sTan[1] - sTan[0], sTan[2] - sTan[3]
    eyeX = max(e[1] - e[0] for e in eTan); eyeY = max(e[2] - e[3] for e in eTan)
    mw = int(min(dw, max(64, np.floor(dw * eyeX / srcX)))) & ~3
    mh = int(min(dh, max(64, np.floor(dh * eyeY / srcY)))) & ~3
    tx, ty = (mw + 31) // 32, (mh + 31) // 32
    meta = dict(dw=dw, dh=dh, mw=mw, mh=mh, ow=eyePx, oh=eyePy, hx=hx, hy=hy, cant=cant)
    os.makedirs(dirn, exist_ok=True)
    json.dump(meta, open(f'{dirn}/meta.json', 'w'))
    for f in range(nframes):
        fd = f'{dirn}/f{f:03d}'
        os.makedirs(fd, exist_ok=True)
        centre = np.array([0.1 + motion * f, 0.0, 0.6])
        R0 = np.eye(3)
        col, z = render(centre, R0, sTan, dw, dh)
        depth = np.where(np.isfinite(z), NEAR / z, 0.0).astype(np.float32)
        rgba = np.concatenate([col, np.ones(col.shape[:2] + (1,))], -1).astype(np.float32)
        rgba.tofile(f'{fd}/color.bin'); depth.tofile(f'{fd}/depth.bin')
        open(f'{fd}/meta.txt', 'w').write(f'{dw} {dh} {mw} {mh} {eyePx} {eyePy} {tx} {ty}\n')
        for k in range(2):
            buf = []
            buf += sTan
            for e in range(2): buf += eTan[e]
            Rs = [rotY(cant), rotY(-cant)]   # eye -> source (canted outward: left eye turns left)
            for e in range(2):   # eM: source -> eye = R^T rows
                for r in range(3): buf += list(Rs[e].T[r]) + [0]
            for e in range(2):
                for r in range(3): buf += list(Rs[e][r]) + [0]
            for e in range(2): buf += [(-1 if e == 0 else 1) * IPD / 2, 0, 0, 0]
            buf += [NEAR, mw, mh, 0.35]
            reach = max(4, int(round(96 * mw / 1920)))
            buf += [reach, 0, (2.0 if mode == 'new' else 1.0), k]
            buf += [1, dw, dh, 0.5]
            if mode == 'new': buf += [tx, ty, f, 0]
            open(f'{fd}/c{k}.bin', 'wb').write(struct.pack(f'{len(buf)}f', *buf))
        # ground truth eyes
        for e in range(2):
            Re = rotY(cant if e == 0 else -cant)
            pos = centre + R0 @ np.array([(-1 if e == 0 else 1) * IPD / 2, 0, 0])
            gc, gz = render(pos, Re, eTan[e], eyePx, eyePy)
            np.save(f'{fd}/gt{e}.npy', gc.astype(np.float32))
            # mask: 0 seen by centre view, 1 disoccluded (hidden in centre view), 2 outside centre view, 3 sky
            h, w = eyePy, eyePx
            u = (np.arange(w) + 0.5) / w; v = (np.arange(h) + 0.5) / h
            uu, vv = np.meshgrid(u, v)
            dc = np.stack([eTan[e][0] + (eTan[e][1] - eTan[e][0]) * uu, eTan[e][2] + (eTan[e][3] - eTan[e][2]) * vv, -np.ones_like(uu)], -1)
            P = pos + (dc * np.where(np.isfinite(gz), gz, 1e6)[..., None]) @ Re.T   # world point
            q = P - centre
            qs = q @ R0
            with np.errstate(divide='ignore', invalid='ignore'):
                su = (qs[..., 0] / -qs[..., 2] - sTan[0]) / (sTan[1] - sTan[0])
                sv = (qs[..., 1] / -qs[..., 2] - sTan[2]) / (sTan[3] - sTan[2])
            inside = (su >= 0) & (su < 1) & (sv >= 0) & (sv < 1) & (qs[..., 2] < 0)
            m = np.full((h, w), 2, np.uint8)
            xi = np.clip((su * dw).astype(int), 0, dw - 1); yi = np.clip((sv * dh).astype(int), 0, dh - 1)
            zc = z[yi, xi]
            vis = np.abs(zc - (-qs[..., 2])) < 0.03 * (-qs[..., 2]) + 0.02
            m[inside & vis] = 0
            m[inside & ~vis] = 1
            m[~np.isfinite(gz) & inside] = 3
            np.save(f'{fd}/mask{e}.npy', m)
    print(json.dumps(meta))


def psnr(a, b, m):
    if m.sum() == 0: return float('nan'), 0
    e = ((a - b) ** 2)[m].mean()
    return 10 * np.log10(1 / max(e, 1e-12)), int(m.sum())


def evaluate(dirn, nframes, tag):
    meta = json.load(open(f'{dirn}/meta.json'))
    w, h = meta['ow'], meta['oh']
    names = ['seen', 'disoccl', 'outside', 'sky']
    res = {n: [] for n in names + ['all']}
    flick = []; flick_gt = []
    prev = None
    for f in range(nframes):
        fd = f'{dirn}/f{f:03d}'
        outs = []
        for e in range(2):
            o = np.fromfile(f'{fd}/out{e}.bin', np.float32).reshape(h, w, 4)[..., :3]
            gt = np.load(f'{fd}/gt{e}.npy'); m = np.load(f'{fd}/mask{e}.npy')
            o = np.clip(o, 0, 1)
            for i, n in enumerate(names): res[n].append(psnr(o, gt, m == i)[0])
            from scipy.ndimage import uniform_filter
            ob = uniform_filter(o, (7, 7, 1)); gb = uniform_filter(gt, (7, 7, 1))
            res.setdefault('dis_lowfreq', []).append(psnr(ob, gb, m == 1)[0])
            dm = m == 1
            res.setdefault('dis_gross_pct', []).append(100.0 * (np.abs(o - gt).max(-1)[dm] > 0.25).mean() if dm.sum() else np.nan)
            res['all'].append(psnr(o, gt, np.ones_like(m, bool))[0])
            outs.append((o, gt, m))
        if prev is not None:
            for e in range(2):
                o, gt, m = outs[e]; po, pg, pm = prev[e]
                mm = (m == 1) & (pm == 1)
                if mm.sum():
                    flick.append(np.abs((o - po) - (gt - pg))[mm].mean())
        prev = outs
        if f == 0 or f == nframes - 1:
            from PIL import Image
            o, gt, m = outs[0]
            err = np.clip(np.abs(o - gt).sum(-1, keepdims=True) * 3, 0, 1).repeat(3, -1)
            mc = np.zeros((h, w, 3)); mc[m == 1] = [1, 0.5, 0]; mc[m == 2] = [1, 0, 0]; mc[m == 3] = [0, 0, 1]
            top = np.concatenate([o, gt], 1); bot = np.concatenate([err, mc * 0.6 + gt * 0.4], 1)
            Image.fromarray((np.concatenate([top, bot], 0) * 255).astype(np.uint8)).save(f'{dirn}/{tag}_f{f}.png')
    out = {n: round(float(np.nanmean(v)), 2) for n, v in res.items()}
    out['flicker_disoccl'] = round(float(np.mean(flick)), 4) if flick else None
    out['size'] = f"{meta['dw']}x{meta['dh']}"
    print(tag, json.dumps(out))


if __name__ == '__main__':
    if sys.argv[1] == 'gen':
        gen(sys.argv[2], int(sys.argv[3]), sys.argv[4], float(sys.argv[5]) if len(sys.argv) > 5 else 0.0,
            float(sys.argv[6]) if len(sys.argv) > 6 else 0.25)
    else:
        evaluate(sys.argv[2], int(sys.argv[3]), sys.argv[4])
