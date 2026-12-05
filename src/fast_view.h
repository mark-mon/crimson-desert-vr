#pragma once
// CDVR 1.4 Fast Stereo Reconstruction: the drawn view covers both eyes (Stereo Recon v2, "the drawn view").
// eyeTan[e] = up, down, left, right (positive tangents, as vrs::HeadSample / xr::HeadsetEyeTangents).
// Out: left, right, up, down (positive) of the union of the two eye frusta, its width grown by 3 % around its centre
// (a point near the eyes is seen further out by the other eye).
inline void FastUnionTangents(const float eyeTan[2][4], float* L, float* R, float* U, float* D) {
    float u = 0, d = 0, l = 0, r = 0;
    for (int e = 0; e < 2; ++e) {
        u = eyeTan[e][0] > u ? eyeTan[e][0] : u;
        d = eyeTan[e][1] > d ? eyeTan[e][1] : d;
        l = eyeTan[e][2] > l ? eyeTan[e][2] : l;
        r = eyeTan[e][3] > r ? eyeTan[e][3] : r;
    }
    const float c = 0.5f * (r - l), hw = 0.5f * (l + r) * 1.03f;
    *L = hw - c;
    *R = hw + c;
    *U = u;
    *D = d;
}
