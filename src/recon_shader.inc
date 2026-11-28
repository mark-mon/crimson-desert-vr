// CDVR stereo reconstruction (warp.cpp, ReconBuild), 1.3.2: the performance path of mark-mon's VR framework (GOTGVR
// 0.6.97, "Stereo reconstruction", chapter 0). ONE centre view is drawn per tick; both eyes are rebuilt from its
// picture and depth on the GPU every frame:
//   Clear    - both eyes' key maps to "nothing"
//   Forward  - every drawn depth texel into BOTH eyes' key maps (nearest wins; the neighbour cell its footprint reaches)
//   Tiles    - per eye, per 32 x 32 key tile with gap cells: ONE copy offset for the whole tile (35 candidates + last
//              frame's, validated on the gap's sources and scored on the border's real colours), colour correction
//   Resolve  - per eye: seen pixels sampled sharp (5-tap Catmull-Rom), cracks closed from the farther side, gaps filled
//              by the tile copy of the real background (4 nearest tiles, bilinear) with the membrane (the copy meets
//              the real background at every border), past the drawn view: the rim band repeated outward (no mirror)
//   Blend    - per eye, only near gaps: the blend band across the fill's edge (row blur weighted by colour likeness,
//              never taking a nearer pixel)
// Camera-local coordinates: x right, y up, z back (the camera looks down -z), as OpenXR view space. Depth texels hold
// near / view distance (reversed infinite projection). Key = asuint(near / distance): bigger = nearer, 0 = nothing.
static const char kReconHlsl[] = R"(
cbuffer C : register(b0) {
    float4 sTan;        // drawn view: tangents left (neg), right, up, down (neg)
    float4 eTan[2];     // each eye's
    float4 eM[2][3];    // rows of each eye's source -> eye rotation (eye-local = M q)
    float4 eR[2][3];    // rows of each eye's eye -> source rotation (q = R p)
    float4 eOff[2];     // each eye's position in the drawn view's axes (game units, eye distance x depth strength)
    float4 misc;        // x near, y key map width, z key map height, w close-object limit (game units, 0 off)
    float4 misc2;       // x gap reach (map cells), y debug, z blend strength b (0..3), w eye of this pass
    float4 misc3;       // x edge guard (cells), y depth width, z depth height (the drawn view's), w infill detail (0..1)
    float4 misc4;       // x tiles across, y tiles down, z frame number, w history valid (last frame's offsets usable)
};
Texture2D<float4> srcColor : register(t0);
Texture2D<float>  srcDepth : register(t1);
Texture2D<float4> blendIn  : register(t2);   // the resolved eye (Blend pass)
RWTexture2D<uint>   map0 : register(u0);
RWTexture2D<uint>   map1 : register(u1);
RWTexture2D<float4> resolved : register(u2);  // Resolve -> (Blend reads it as t2)
RWTexture2D<float4> outColor : register(u3);  // the eye image
RWTexture2D<float4> tileA : register(u4);     // x, y copy offset (cells), z valid, w has gap
RWTexture2D<float4> tileB : register(u5);     // rgb colour correction, a background key (as float)
RWTexture2D<float4> tilePrev : register(u6);  // last frame's tileA of this eye
SamplerState lin : register(s0);

static const uint NONE = 0;

float3 Ray(float2 uv, float4 t) { return float3(lerp(t.x, t.y, uv.x), lerp(t.z, t.w, uv.y), -1); }
float2 ToUv(float3 e, float4 t) { float2 q = e.xy / -e.z; return float2((q.x - t.x) / (t.y - t.x), (q.y - t.z) / (t.w - t.z)); }
// close-object limit: nearer than L the eye offset shrinks so the depth keeps growing, but slower (continuous at L)
float Gain(float z) { float L = misc.w; return (L > 0 && z < L) ? (z / L) * (1 + log(L / max(z, 1e-4))) : 1; }
float3 ToEye(float3 q, int e) { return float3(dot(eM[e][0].xyz, q), dot(eM[e][1].xyz, q), dot(eM[e][2].xyz, q)); }
float3 ToSrc(float3 p, int e) { return float3(dot(eR[e][0].xyz, p), dot(eR[e][1].xyz, p), dot(eR[e][2].xyz, p)); }
int2 MapSize() { return int2(misc.y, misc.z); }

[numthreads(16, 16, 1)] void Clear(uint3 id : SV_DispatchThreadID) { map0[id.xy] = NONE; map1[id.xy] = NONE; }

void Splat(int e, float3 ps, float g, uint2 size) {
    float3 pe = ToEye(ps - eOff[e].xyz * g, e);
    if (pe.z >= -0.001) return;
    float2 t = ToUv(pe, eTan[e]);
    if (any(t < 0) || any(t >= 1)) return;
    float2 f = t * size;
    uint2 at = uint2(f);
    uint key = asuint(misc.x / -pe.z), old;   // bigger key = nearer: nearest wins
    if (e == 0) InterlockedMax(map0[at], key, old); else InterlockedMax(map1[at], key, old);
    // footprint: the neighbour cells this texel's area reaches into (keeps one-cell cracks out of slanted surfaces)
    float2 fr = frac(f);
    uint2 nx = uint2(fr.x >= 0.5 ? min(at.x + 1, size.x - 1) : (at.x > 0 ? at.x - 1 : 0), at.y);
    uint2 ny = uint2(at.x, fr.y >= 0.5 ? min(at.y + 1, size.y - 1) : (at.y > 0 ? at.y - 1 : 0));
    if (e == 0) { InterlockedMax(map0[nx], key, old); InterlockedMax(map0[ny], key, old); }
    else { InterlockedMax(map1[nx], key, old); InterlockedMax(map1[ny], key, old); }
}

[numthreads(16, 8, 1)] void Forward(uint3 id : SV_DispatchThreadID) {
    uint2 dsize = uint2(misc3.y, misc3.z), size = uint2(misc.y, misc.z);
    if (id.x >= dsize.x || id.y >= dsize.y) return;
    float d = srcDepth[id.xy];
    if (!(d > 1e-7)) return;   // sky / nothing: no surface (the eyes see the sky through the edge rule)
    float z = misc.x / d;
    float2 uv = (id.xy + 0.5) / float2(dsize);
    float3 ps = Ray(uv, sTan) * z;
    float g = Gain(z);
    Splat(0, ps, g, size);
    Splat(1, ps, g, size);
}

uint Key(int e, int2 q) { int2 s = MapSize(); q = clamp(q, int2(0, 0), s - 1); return e == 0 ? map0[q] : map1[q]; }
bool Inside(int2 q) { int2 s = MapSize(); return all(q >= 0) && all(q < s); }
// the drawn picture's uv of a surface seen by eye e along the ray through uv at the key's distance
bool SrcUvZ(int e, float2 uv, uint key, out float2 s, out float zs) {
    s = 0; zs = 0;
    if (key == NONE) return false;
    float z = misc.x / asfloat(key);
    float3 q = ToSrc(Ray(uv, eTan[e]) * z, e);
    float3 ps = q + eOff[e].xyz * Gain(-q.z);
    if (ps.z >= -0.001) return false;
    s = ToUv(ps, sTan);
    zs = -ps.z;
    return all(s >= 0) && all(s <= 1);
}
bool SrcUv(int e, float2 uv, uint key, out float2 s) { float zs; return SrcUvZ(e, uv, key, s, zs); }
float2 CellUv(int2 c) { return (c + 0.5) / float2(MapSize()); }
float4 Pic(float2 s) { return srcColor.SampleLevel(lin, saturate(s), 0); }
// sharp resampling: Catmull-Rom with 5 bilinear taps (corners dropped, renormalised), clamped to the 2 x 2 texels around
float4 SampleSharp(float2 uv) {
    float2 sz; srcColor.GetDimensions(sz.x, sz.y);
    float2 p = uv * sz, tc = floor(p - 0.5) + 0.5, f = p - tc;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2, t12 = (tc + w2 / w12) / sz, t0 = (tc - 1) / sz, t3 = (tc + 2) / sz;
    float4 c = srcColor.SampleLevel(lin, float2(t12.x, t0.y), 0) * (w12.x * w0.y) +
               srcColor.SampleLevel(lin, float2(t0.x, t12.y), 0) * (w0.x * w12.y) +
               srcColor.SampleLevel(lin, float2(t12.x, t12.y), 0) * (w12.x * w12.y) +
               srcColor.SampleLevel(lin, float2(t3.x, t12.y), 0) * (w3.x * w12.y) +
               srcColor.SampleLevel(lin, float2(t12.x, t3.y), 0) * (w12.x * w3.y);
    float ws = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    c /= ws;
    float2 b = (tc + 0.5) / sz, o = 1 / sz;   // clamp to the 2 x 2 texels around (no ringing)
    float4 a0 = srcColor.SampleLevel(lin, b - 0.5 * o, 0), a1 = srcColor.SampleLevel(lin, b + float2(0.5, -0.5) * o, 0);
    float4 a2 = srcColor.SampleLevel(lin, b + float2(-0.5, 0.5) * o, 0), a3 = srcColor.SampleLevel(lin, b + 0.5 * o, 0);
    return clamp(c, min(min(a0, a1), min(a2, a3)), max(max(a0, a1), max(a2, a3)));
}
// a surface at source distance zs: the sharp sample where the 2 x 2 texels around are all that surface; at a
// silhouette only the texels at its distance (the filter would otherwise pull the nearer object's colour across the
// edge: a one-pixel ghost of the object along every gap and edge)
float SrcZ(int2 q, float2 sz) {
    q = clamp(q, int2(0, 0), int2(sz) - 1);
    float d = srcDepth[int2(float2(q) * float2(misc3.y, misc3.z) / sz)];
    return d > 1e-7 ? misc.x / d : 1e30;
}
float4 SampleAtF(float2 uv, float zs, bool sharp) {
    float2 sz; srcColor.GetDimensions(sz.x, sz.y);
    float2 p = uv * sz - 0.5;
    int2 i0 = int2(floor(p));
    float2 f = p - i0;
    // the 4 x 4 texels around: a texel "at the surface" is within 4 % of zs; an "edge" texel has a much nearer
    // neighbour (its colour is the anti-aliased mix with the object in front - a one-pixel outline of the object
    // that would stay behind on the background when the object moves away in the other eye)
    float z[4][4];
    [unroll] for (int y = 0; y < 4; ++y) [unroll] for (int x = 0; x < 4; ++x) z[y][x] = SrcZ(i0 + int2(x - 1, y - 1), sz);
    const float tol = 0.04 * zs + 0.02;
    float4 acc = 0, accE = 0; float ws = 0, wsE = 0; bool clean = true;
    float bestDz = 1e30; float4 best = 0;
    [unroll] for (int j = 0; j < 4; ++j) {
        int jx = (j & 1) + 1, jy = (j >> 1) + 1;
        int2 q = clamp(i0 + int2(j & 1, j >> 1), int2(0, 0), int2(sz) - 1);
        float zq = z[jy][jx];
        float4 c = srcColor[q];
        float dz = abs(zq - zs);
        if (dz < bestDz) { bestDz = dz; best = c; }
        float w = ((j & 1) ? f.x : 1 - f.x) * ((j >> 1) ? f.y : 1 - f.y);
        if (dz > tol) { clean = false; continue; }
        float zn = min(min(z[jy][jx - 1], z[jy][jx + 1]), min(z[jy - 1][jx], z[jy + 1][jx]));
        if (zn < 0.85 * zq) { clean = false; accE += c * w; wsE += w; continue; }
        acc += c * w; ws += w;
    }
    if (clean) return sharp ? SampleSharp(uv) : acc / ws;
    if (ws > 1e-4) return acc / ws;
    // only edge texels or none at that distance: the nearest clean texel at the distance along the row / column
    for (int k = 1; k <= 3; ++k)
        for (int d = 0; d < 4; ++d) {
            int2 o = d == 0 ? int2(-k, 0) : d == 1 ? int2(k + 1, 0) : d == 2 ? int2(0, -k) : int2(0, k + 1);
            int2 q = i0 + int2(f.x > 0.5 ? 1 : 0, f.y > 0.5 ? 1 : 0) * int2(d >= 2 ? 1 : 0, d < 2 ? 1 : 0) + o;
            float zq = SrcZ(q, sz);
            if (abs(zq - zs) > tol) continue;
            float zn = min(min(SrcZ(q - int2(1, 0), sz), SrcZ(q + int2(1, 0), sz)), min(SrcZ(q - int2(0, 1), sz), SrcZ(q + int2(0, 1), sz)));
            if (zn < 0.85 * zq) continue;
            return srcColor[clamp(q, int2(0, 0), int2(sz) - 1)];
        }
    if (wsE > 1e-4) return accE / wsE;
    return best;
}
float4 SampleAt(float2 uv, float zs) { return SampleAtF(uv, zs, true); }
// the picture at a key cell (its centre ray), valid if the cell has a surface inside the drawn view. Only texels at
// the cell's distance: the cells beside a gap sit next to the object in the picture too, and a plain bilinear tap
// there mixes the object in (it biased the tile colour correction and the membrane towards the object's colour)
bool CellColor(int e, int2 c, out float4 col, out uint k) {
    col = 0; k = Key(e, c);
    float2 s; float zs;
    if (!Inside(c) || !SrcUvZ(e, CellUv(c), k, s, zs)) return false;
    col = SampleAtF(s, zs, false);
    return true;
}

// an empty cell whose ray (at infinity) meets the sky in the drawn picture: the sky has no parallax, so the picture
// there is exact (no gap fill: a copy of the background beside an object's top would paint the object into the sky)
bool SkyAt(float3 v) {
    if (v.z >= 0) return false;
    float2 t = ToUv(v, sTan);
    if (any(t < 0) || any(t >= 1)) return false;
    int2 dp = int2(t * float2(misc3.y, misc3.z));
    return !(srcDepth[dp] > 1e-7);
}
bool SkyCell(int e, int2 c) { return SkyAt(ToSrc(Ray(CellUv(c), eTan[e]), e)); }

// ---------------------------------------------------------------- classification of an empty cell
// row search both ways (1..4 cells, then a growing stride up to reach); crack = both sides close, same distance
struct Gap { int kind; int dir; int db; int df; uint kb; uint kf; };   // kind 0 seen, 1 crack, 2 gap, 3 past the view / sky,
                                                                       // 4 sky behind an object's edge (db: source texels to the sky)
Gap Classify(int e, int2 at) {
    Gap g; g.kind = 0; g.dir = 0; g.db = 0; g.df = 0; g.kb = Key(e, at); g.kf = 0;
    if (g.kb != NONE) return g;
    // past the drawn view: the ray at infinity leaves it -> edge fill, not a gap
    float3 v = ToSrc(Ray(CellUv(at), eTan[e]), e);
    float2 t = v.z < 0 ? ToUv(v, sTan) : float2(-1, -1);
    if (any(t < 0) || any(t > 1)) { g.kind = 3; return g; }
    if (SkyAt(v)) { g.kind = 3; return g; }   // sky: exact from the picture (Resolve's kind 3 inside the view)
    int reach = (int)misc2.x;
    uint kl = NONE, kr = NONE; int dl = 0, dr = 0;
    int stride = max(1, reach / 24);
    for (int i = 1; i <= reach && (kl == NONE || kr == NONE); i += (i < 4 ? 1 : stride)) {
        if (kl == NONE && at.x - i >= 0) { uint k = Key(e, at - int2(i, 0)); if (k != NONE) { kl = k; dl = i; } }
        if (kr == NONE && at.x + i < MapSize().x) { uint k = Key(e, at + int2(i, 0)); if (k != NONE) { kr = k; dr = i; } }
    }
    // one side has nothing up to the reach: if the picture shows sky that way (beside the object the ray meets at
    // infinity), the gap is sky - the sky the picture shows next to the object, never the object
    if ((kl == NONE) != (kr == NONE)) {
        int sd = kl == NONE ? -1 : 1;   // the empty side
        float2 dsz = float2(misc3.y, misc3.z);
        int2 p0 = int2(t * dsz);
        for (int j = 1; j <= 96; j += (j < 8 ? 1 : 4)) {
            int2 pq = p0 + int2(sd * j, 0);
            if (pq.x < 0 || pq.x >= (int)dsz.x) break;
            if (!(srcDepth[pq] > 1e-7)) { g.kind = 4; g.dir = sd; g.db = j; return g; }
        }
    }
    if (kl != NONE && kr != NONE && dl + dr <= 6 && abs(asfloat(kl) - asfloat(kr)) <= 0.03 * max(asfloat(kl), asfloat(kr))) {
        g.kind = 1; g.kb = max(kl, kr); return g;   // crack: the nearer side, treated as seen
    }
    g.kind = 2;
    if (kl != NONE && kr != NONE) {   // the background is the deeper side (smaller key)
        if (kl <= kr) { g.dir = -1; g.kb = kl; g.db = dl; g.kf = kr; g.df = dr; }
        else          { g.dir = 1;  g.kb = kr; g.db = dr; g.kf = kl; g.df = dl; }
    } else if (kl != NONE) { g.dir = -1; g.kb = kl; g.db = dl; }
    else if (kr != NONE) { g.dir = 1; g.kb = kr; g.db = dr; }
    else g.kind = 3;
    return g;
}
// a cell deep enough to be the background behind this gap (zthr of the spec, on keys: key = near / distance)
uint KeyThr(uint kb, uint kf) {
    float db = misc.x / asfloat(kb);
    if (kf == NONE) return asuint(misc.x / (0.85 * db));
    float zf = misc.x / asfloat(kf);
    float th = zf < 0.7 * db ? sqrt(db * zf) : 0.85 * min(db, zf);
    return asuint(misc.x / th);
}

// ---------------------------------------------------------------- Tiles: one copy offset per 32 x 32 key tile
groupshared int2 gsGap[32];
groupshared int2 gsBorder[32];
groupshared float4 gsBorderCol[32];
groupshared uint gsBorderKey[32];
groupshared int gsNGap, gsNBorder;
groupshared int gsSide[32], gsW[32];
groupshared uint gsKb[32];
groupshared float gsCost[48];
groupshared float4 gsCorr[48];
groupshared int2 gsCand[48];
groupshared int gsSideT, gsWT;
groupshared uint gsKbT;

uint Hash(uint x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }

[numthreads(128, 1, 1)] void Tiles(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex) {
    const int e = (int)misc2.w;
    int2 t0 = int2(gid.xy) * 32;
    if (gi == 0) { gsNGap = 0; gsNBorder = 0; }
    GroupMemoryBarrierWithGroupSync();
    // 1) classify the tile's cells (8 per thread, hashed order so the 32 samples spread over the tile)
    // the same samples every frame (a per-frame seed made the costs noisy, and the held offset switched on noise)
    uint seed = Hash(gid.x * 7919u + gid.y * 104729u);
    for (int j = 0; j < 8; ++j) {
        uint idx = (gi * 8 + j);
        uint h = Hash(idx ^ seed) & 1023u;
        int2 c = t0 + int2(h & 31u, h >> 5);
        if (!Inside(c)) continue;
        uint k = Key(e, c);
        if (k == NONE) {
            if (SkyCell(e, c)) continue;   // sky: no gap
            // empty: a gap if most of its 3 x 3 is empty too (cracks are closed in the resolve)
            int n = 0;
            for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) n += Key(e, c + int2(x, y)) != NONE ? 1 : 0;
            if (n < 5) { int s; InterlockedAdd(gsNGap, 1, s); if (s < 32) gsGap[s] = c; }
        } else {
            // seen, within 3 cells of a gap along the row or column: a border sample
            bool near = false;
            for (int r = 1; r <= 3 && !near; ++r)
                near = Key(e, c + int2(r, 0)) == NONE || Key(e, c - int2(r, 0)) == NONE || Key(e, c + int2(0, r)) == NONE || Key(e, c - int2(0, r)) == NONE;
            if (near) {
                float4 col; uint kk;
                if (CellColor(e, c, col, kk)) { int s; InterlockedAdd(gsNBorder, 1, s); if (s < 32) { gsBorder[s] = c; gsBorderCol[s] = col; gsBorderKey[s] = kk; } }
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    int nGap = min(gsNGap, 32), nBorder = min(gsNBorder, 32);
    if (nGap == 0) {
        if (gi == 0) { tileA[gid.xy] = float4(0, 0, 0, 0); tileB[gid.xy] = 0; }
        return;
    }
    // 2) each gap sample: its background side, gap width and background key
    if ((int)gi < nGap) {
        Gap g = Classify(e, gsGap[gi]);
        gsSide[gi] = g.kind == 2 ? g.dir : 0;
        gsW[gi] = g.kind == 2 ? g.db + g.df : 0;
        gsKb[gi] = g.kind == 2 ? g.kb : NONE;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0) {
        int votes = 0, wsum = 0, wn = 0; uint kbMin = 0xFFFFFFFF;
        for (int i = 0; i < nGap; ++i) { votes += gsSide[i]; if (gsSide[i] != 0) { wsum += gsW[i]; ++wn; kbMin = min(kbMin, gsKb[i]); } }
        gsSideT = votes >= 0 ? 1 : -1;
        gsWT = wn ? wsum / wn : 8;
        gsKbT = wn ? kbMin : NONE;
    }
    GroupMemoryBarrierWithGroupSync();
    // 3) candidates: D = s * (W + guard + 1 + cdx), cdx in {0, 8, 22, 46, 90}, cdy in {-24, -12, -6, 0, 6, 12, 24}; 35 + last frame's
    const int cdxs[5] = {0, 8, 22, 46, 90};
    const int cdys[7] = {-24, -12, -6, 0, 6, 12, 24};
    int nCand = 35;
    if (gi < 35) {
        int D = gsSideT * (gsWT + (int)misc3.x + 1 + cdxs[gi / 7]);
        gsCand[gi] = int2(D, cdys[gi % 7]);
    }
    if (gi == 35) {
        float4 p = tilePrev[gid.xy];
        gsCand[35] = (misc4.w > 0.5 && p.z > 0.5) ? int2(p.xy) : int2(0, 0);
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi < 36) {
        int2 D = gsCand[gi];
        float cost = 1e9; float4 corr = 0;
        bool prevOk = gi < 35 || any(D != 0);
        if (prevOk && gsKbT != NONE) {
            // valid: >= 85 % of the gap samples' sources are seen and deep enough (the background, not the object)
            uint thr = asuint(misc.x / (0.85 * misc.x / asfloat(gsKbT)));
            int ok = 0;
            for (int i = 0; i < nGap; ++i) { uint k = Key(e, gsGap[i] + D); ok += (Inside(gsGap[i] + D) && k != NONE && k <= thr) ? 1 : 0; }
            if (ok * 100 >= nGap * 85) {
                // cost: the copy at each border sample against its real colour; corr = mean(real - copy)
                float err = 0; float4 cs = 0; int n = 0;
                for (int b = 0; b < nBorder; ++b) {
                    // only the background's border (the object's side of the gap would bias the colour correction
                    // towards the object: a tinted fill)
                    if (gsBorderKey[b] > thr) continue;
                    float4 col; uint kk;
                    if (!CellColor(e, gsBorder[b] + D, col, kk)) continue;
                    float4 dlt = gsBorderCol[b] - col;
                    err += dot(dlt.rgb, dlt.rgb); cs += dlt; ++n;
                }
                if (n > 0) {
                    cost = err / n + 1e-4 * (abs(D.y) + abs(D.x)) ;
                    corr = cs / n;
                } else cost = 0.05 + 1e-4 * (abs(D.y) + abs(D.x));   // no border colour to compare: valid but unscored
            }
        }
        gsCost[gi] = cost; gsCorr[gi] = corr;
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0) {
        int best = -1; float bc = 1e9;
        for (int i = 0; i < 35; ++i) if (gsCost[i] < bc) { bc = gsCost[i]; best = i; }
        // last frame's offset kept while it is nearly as good (no flicker between equal copies)
        if (gsCost[35] < 1e8 && gsCost[35] <= 1.3 * bc + 1e-5) best = 35;
        if ((best >= 0 && bc < 1e8) || best == 35) {
            float4 c = gsCorr[best];
            c.rgb = clamp(c.rgb, -0.15, 0.15);
            tileA[gid.xy] = float4(gsCand[best], 1, 1);
            tileB[gid.xy] = float4(c.rgb, asfloat(gsKbT));
        } else {
            tileA[gid.xy] = float4(0, 0, 0, 1);
            tileB[gid.xy] = float4(0, 0, 0, asfloat(gsKbT));
        }
    }
}

// ---------------------------------------------------------------- Resolve
// a tile with a valid copy near this one (the tile fix: within 3 tiles)
bool TileAt(int2 t, out float4 a, out float4 b) {
    int2 nt = int2(misc4.xy);
    a = 0; b = 0;
    for (int r = 0; r <= 3; ++r)
        for (int y = -r; y <= r; ++y) for (int x = -r; x <= r; ++x) {
            if (max(abs(x), abs(y)) != r) continue;
            int2 q = t + int2(x, y);
            if (any(q < 0) || any(q >= nt)) continue;
            float4 aa = tileA[q];
            if (aa.z > 0.5) { a = aa; b = tileB[q]; return true; }
        }
    return false;
}
// the tile copy at a gap cell: the four nearest tiles, bilinear weights; a source counts only if seen and deep enough
bool PatchFill(int e, float2 uv, int2 at, uint thrKey, out float4 col) {
    col = 0;
    float2 tp = (at + 0.5) / 32.0 - 0.5;
    int2 t0 = int2(floor(tp));
    float2 f = tp - t0;
    float4 acc = 0; float ws = 0;
    for (int j = 0; j < 4; ++j) {
        int2 t = t0 + int2(j & 1, j >> 1);
        float w = ((j & 1) ? f.x : 1 - f.x) * ((j >> 1) ? f.y : 1 - f.y);
        if (w <= 0) continue;
        float4 a, b;
        if (!TileAt(clamp(t, int2(0, 0), int2(misc4.xy) - 1), a, b)) continue;
        int2 src = at + int2(a.xy);
        uint k = Key(e, src);
        if (!Inside(src) || k == NONE || k > thrKey) continue;
        float2 s; float zs;
        float2 suv = uv + a.xy / float2(MapSize());   // the same sub-cell position, offset
        if (!SrcUvZ(e, suv, k, s, zs)) continue;
        acc += (SampleAt(s, zs) + float4(b.rgb, 0)) * w; ws += w;
    }
    if (ws < 1e-3) return false;
    col = acc / ws;
    return true;
}
// the copy at a cell (bilinear is fine: the membrane uses only its low frequencies)
bool CopyAt(int e, int2 c, uint thrKey, out float4 col) { return PatchFill(e, CellUv(c), c, thrKey, col); }

float4 Median3(float4 a, float4 b, float4 c) { return max(min(a, b), min(max(a, b), c)); }

[numthreads(16, 8, 1)] void Resolve(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    outColor.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    const int e = (int)misc2.w;
    float2 uv = (id.xy + 0.5) / float2(w, h);
    int2 at = clamp(int2(uv * MapSize()), int2(0, 0), MapSize() - 1);
    Gap g = Classify(e, at);
    // a lone empty cell inside a surface (3 x 3 mostly seen): a crack -> the farthest neighbour
    if (g.kind == 2 || g.kind == 3) {
        uint farK = 0xFFFFFFFF; int n = 0;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) { uint k = Key(e, at + int2(x, y)); if (k != NONE) { ++n; farK = min(farK, k); } }
        if (n >= 5) { g.kind = 1; g.kb = farK; }
    }
    float4 color = 0;
    int kind = g.kind;
    float2 s;
    if (kind == 0 || kind == 1) {
        float zs;
        if (SrcUvZ(e, uv, g.kb, s, zs)) color = SampleAt(s, zs);
        else kind = 3;
    }
    if (kind == 2) {
        uint thr = KeyThr(g.kb, g.kf);
        float4 copy;
        if (PatchFill(e, uv, at, thr, copy)) {
            // membrane: the copy meets the real background at its borders (row, then up and down)
            float4 sumD = 0; float sumW = 0;
            {   // row border: median of the real background 2, 3, 4 cells past its edge vs the copy next to it
                int2 edge = at + int2(g.dir * g.db, 0);
                float4 r2, r3, r4, cpy; uint k2, k3, k4;
                bool a2 = CellColor(e, edge + int2(g.dir * 2, 0), r2, k2), a3 = CellColor(e, edge + int2(g.dir * 3, 0), r3, k3),
                     a4 = CellColor(e, edge + int2(g.dir * 4, 0), r4, k4);
                if (a2 && a3 && a4 && CopyAt(e, edge - int2(g.dir, 0), thr, cpy)) {
                    float4 d = Median3(r2, r3, r4) - cpy;
                    if (abs(d.r) + abs(d.g) + abs(d.b) < 0.3) { float wv = 1.0 / max(g.db, 1); sumD += d * wv; sumW += wv; }
                }
            }
            const int steps[10] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32};
            for (int vd = -1; vd <= 1; vd += 2) {
                int prev = 0;
                for (int i = 0; i < 10; ++i) {
                    int2 c = at + int2(0, vd * steps[i]);
                    if (!Inside(c)) break;
                    uint k = Key(e, c);
                    if (k == NONE) { prev = steps[i]; continue; }
                    if (k > thr) break;   // nearer than the background: the object - no border here
                    float4 real, cpy; uint kk;
                    if (CellColor(e, c + int2(0, vd * 2), real, kk) && kk != NONE && kk <= thr && CopyAt(e, at + int2(0, vd * prev), thr, cpy)) {
                        float4 d = real - cpy;
                        if (abs(d.r) + abs(d.g) + abs(d.b) < 0.3) { float wv = 1.0 / steps[i]; sumD += d * wv; sumW += wv; }
                    }
                    break;
                }
            }
            color = copy;
            if (sumW > 0) color += (sumD / sumW) * min(1.0, 3.0 * sumW);
        } else {
            // no valid tile copy: the background beside the gap, 6 taps along the row (weights exp(-0.45 j))
            float4 acc = 0; float ws = 0;
            int guard = (int)misc3.x;
            for (int j = 0; j < 6; ++j) {
                int2 c = at + int2(g.dir * (g.db + guard + j), 0);
                float4 col; uint k;
                if (!CellColor(e, c, col, k) || k > thr) continue;
                float wj = exp(-0.45 * j);
                acc += col * wj; ws += wj;
            }
            if (ws > 0) color = acc / ws; else kind = 3;
        }
    }
    if (kind == 4) {   // sky behind an object's edge: the picture's sky just past the object, same row
        float3 v = ToSrc(Ray(uv, eTan[e]), e);
        float2 t = ToUv(v, sTan);
        color = Pic(t + float2((g.db + 1.0) * g.dir / misc3.y, 0));
    }
    if (kind == 3) {
        // edge fill: where the eye sees past the drawn view's side, the band just inside the side repeated outward
        // in the same direction (no mirror), softened with distance, joined smoothly to the rim
        float3 v = ToSrc(Ray(uv, eTan[e]), e);
        float2 t = v.z < 0 ? ToUv(v, sTan) : uv;
        float2 tc = saturate(t);
        float dx = max(abs(t.x - tc.x), abs(t.y - tc.y));
        if (dx > 0) {
            float P = 0.04;
            float f = fmod(dx, P);
            float2 dirv = sign(t - tc);
            float2 xs = tc - dirv * (P - f);
            float4 acc = 0; float ws = 0;
            float rad = 0.1 * dx;
            for (int j = -3; j <= 3; ++j) {
                float2 o = (abs(dirv.x) > 0 ? float2(0, 1) : float2(1, 0)) * rad * j / 3.0;
                float wj = 1 - abs(j) / 4.0;
                acc += Pic(xs + o) * wj; ws += wj;
            }
            float4 band = acc / ws;
            float4 rim = Pic(tc);
            float px = dx * max(misc3.y, misc3.z);
            color = lerp(rim, band, smoothstep(0, 12, px));
        } else color = Pic(tc);
    }
    if (misc2.y >= 0.5) {   // debug: orange = gap filled, red = edge fill / nothing, blue = crack
        float3 tint = kind == 2 ? float3(1, 0.5, 0) : kind == 3 ? float3(1, 0, 0) : kind == 1 ? float3(0, 0.4, 1) : color.rgb;
        if (kind != 0) color.rgb = color.rgb * 0.35 + tint * 0.65;
    }
    color.a = (kind == 2) ? 0.0 : 1.0;   // a = 0 marks filled pixels for the blend band
    resolved[id.xy] = color;
    outColor[id.xy] = float4(color.rgb, 1);
}

// ---------------------------------------------------------------- Blend band (only near gaps)
[numthreads(16, 8, 1)] void Blend(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    outColor.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    const int e = (int)misc2.w;
    float b = misc2.z;
    if (b <= 0) return;
    int R = (int)round(6 * max(1.0, b));
    float s = min(0.3 * b, 0.9), detail = misc3.w;
    int2 p = int2(id.xy);
    float4 c0 = blendIn[p];
    bool filled = c0.a < 0.5;
    float wgt = 0;
    if (filled) {   // in the fill: the nearest real pixel i <= 3 away along the row
        int i = 0;
        for (int k = 1; k <= 3 && i == 0; ++k) if (blendIn[p + int2(k, 0)].a > 0.5 || blendIn[p - int2(k, 0)].a > 0.5) i = k;
        if (i == 0) return;
        wgt = s * (1 - detail) * (1 - (i - 1) / 3.0);
    } else {        // in the background: the nearest gap i <= R away
        int i = 0;
        for (int k = 1; k <= R && i == 0; ++k) {
            int2 q1 = clamp(p + int2(k, 0), int2(0, 0), int2(w, h) - 1), q2 = clamp(p - int2(k, 0), int2(0, 0), int2(w, h) - 1);
            if (blendIn[q1].a < 0.5 || blendIn[q2].a < 0.5) i = k;
        }
        if (i == 0) return;
        // only the background side of the fill blends (a nearer pixel - the object - never does)
        float2 uv = (id.xy + 0.5) / float2(w, h);
        uint k0 = Key(e, clamp(int2(uv * MapSize()), int2(0, 0), MapSize() - 1));
        wgt = s * (1 - (i - 0.5) / (R + 0.5));
        // blur taps nearer than this pixel get no weight
        float4 acc = c0; float ws = 1;
        for (int k = 1; k <= 4; ++k) {
            for (int sd = -1; sd <= 1; sd += 2) {
                int2 q = clamp(p + int2(sd * k, 0), int2(0, 0), int2(w, h) - 1);
                float2 quv = (q + 0.5) / float2(w, h);
                uint kq = Key(e, clamp(int2(quv * MapSize()), int2(0, 0), MapSize() - 1));
                if (kq != NONE && k0 != NONE && kq > k0 + (k0 >> 5)) continue;
                float4 cq = blendIn[q];
                float like = exp(-8 * dot(abs(cq.rgb - c0.rgb), 1));
                float wk = (1 - 0.2 * k) * like;
                acc += cq * wk; ws += wk;
            }
        }
        outColor[p] = float4(lerp(c0.rgb, (acc / ws).rgb, wgt), 1);
        return;
    }
    float4 acc = c0; float ws = 1;
    for (int k = 1; k <= 4; ++k)
        for (int sd = -1; sd <= 1; sd += 2) {
            int2 q = clamp(p + int2(sd * k, 0), int2(0, 0), int2(w, h) - 1);
            float4 cq = blendIn[q];
            float like = exp(-8 * dot(abs(cq.rgb - c0.rgb), 1));
            float wk = (1 - 0.2 * k) * like;
            acc += cq * wk; ws += wk;
        }
    outColor[p] = float4(lerp(c0.rgb, (acc / ws).rgb, wgt), 1);
}
)";
