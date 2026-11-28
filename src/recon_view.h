#pragma once
// CDVR 1.3.2: the reconstruction's drawn centre view, "eye size" (GOTGVR 0.6.97, Stereo reconstruction 0.3).
// One eye is wE = tO + tI wide (outer + inner tangent). The centre camera looks straight ahead with a symmetric
// frustum +-hx, +-hy:
//   hxEye  = wE / 2               (one eye wide: the headset's own pixel count)
//   hxFull = covers both eyes' outer edges (about the outer tangent; reference 1.637 for tO 1.607)
//   hx     = hxEye + cover * (hxFull - hxEye)      cover = ReconEyeCover, default 0.5
// The render keeps the headset's density d = eyePx / wE, so the width is d * 2 hx (reference 3930 instead of the
// 4440 "wide" view). What the view does not cover of each eye's outer strip is the edge fill (rim repeat).
// t[e] = {up, down, left, right} (positive tangents), eye 0 = left (outer side = left), eye 1 = right.
#include <algorithm>

namespace reconview {
inline bool EyeSizeView(const float t[2][4], float cover, float* hx, float* hy) {
    const float wE = (std::max)(t[0][2] + t[0][3], t[1][2] + t[1][3]);
    if (wE < 0.1f) return false;
    const float tO = (std::max)(t[0][2], t[1][3]);
    const float hxEye = wE * 0.5f;
    const float hxFull = (std::max)(hxEye, tO * 1.0187f);
    cover = (std::clamp)(cover, 0.f, 1.f);
    *hx = hxEye + cover * (hxFull - hxEye);
    *hy = (std::max)((std::max)(t[0][0], t[0][1]), (std::max)(t[1][0], t[1][1]));
    return *hy > 0.05f;
}
}  // namespace reconview
