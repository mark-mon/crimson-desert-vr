#pragma once
// CDVR 1.3: first person built into the mod - the game's own player camera presets
// (ActionChart/Xml/Description/PlayerCameraPreset*.xml) are rewritten in memory as the game parses them, so no preset
// mod has to be installed. The rules follow TrueFirstPerson 1.35 (timpadge) and Realistic First-Person Camera, checked
// against the current CrimsonDesert.exe (every attribute used below is read by its preset parser):
//   * every gameplay preset of the player (Player_*: on foot, weapons, aim, lock-on / parry, mounts, gliding,
//     swimming, climbing, every character) gets zoom level 0 on the face bone (B_face_com; the head bone as an option)
//     with no orbit distance, and the head mesh cut away in front of the camera (MeshCutOffset),
//   * the game's own level-0 "DisableOn" (weapon out, remote catch, catcher) is dropped - that is what threw the camera
//     out of the head in combat,
//   * the camera never hides the character it sits in (DisableHidePivotActor) and its near plane is 10 cm,
//   * the running look-ahead (OffsetByVelocity) is 0: in VR it moved your eyes away from your head,
//   * optional: InitLevel 0 (start in first person).
// Scripted / sequencer / inspection / housing / dyeing / mini-game cameras are left as the game made them.
// Pure text transform (no Windows code) so it can be tested on any platform.
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace fppresets {

struct XformOptions {
    const char* bone = "B_face_com";
    float meshCut = -0.06f;      // 0 = keep the head mesh
    float upOffset = 0.01f;
    float frontOffset = 0.0f;
    bool initFirstPerson = false;  // ZoomLevelInfo InitLevel="0" on the presets that get level 0
    float zoomDamp = 0.f;          // 1.3.4: OFF. 1.3.2 / 1.3.3 wrote ZoomInDampSpeed / ZoomOutDampSpeed on the player presets;
                                   // the game knows them only on lock-on presets: the preset file failed to load and the
                                   // game quit at startup. Kept for reference only - never turn on for TPS / Aim presets.
};
struct XformStats { int presets = 0, changed = 0, levelsRewritten = 0, levelsAdded = 0, velocity = 0, skipped = 0, alreadyFp = 0; };

namespace detail {
inline bool StartsWith(const std::string& s, size_t at, const char* p) { return s.compare(at, strlen(p), p) == 0; }
inline bool Excluded(const std::string& name) {
    static const char* kSkip[] = {"Inspect", "Housing", "Dyeing", "Binoculars", "MiniGame", "Minigame", "ClawMachine", "Telescope",
                                  "Eavesdrop", "DeadCamera", "Dead_", "CameraFixed", "FixedZoom", "Barber", "Sequencer", "Fishing_Aim_Bobber",
                                  "Interaction_TwoTarget", "Wanted_TwoTarget", "StartAggro_TwoTarget", "PushingObject_TwoTarget", "Housing"};
    for (const char* k : kSkip)
        if (name.find(k) != std::string::npos) return true;
    return false;
}
// the value of attribute `a` inside the tag text [b, e), or "" (found = false)
inline std::string Attr(const std::string& s, size_t b, size_t e, const char* a, bool* found = nullptr) {
    const std::string key = std::string(" ") + a + "=\"";
    size_t p = s.find(key, b);
    if (found) *found = false;
    if (p == std::string::npos || p >= e) {
        // also a tab / newline before the attribute
        for (const char* ws : {"\t", "\n", "\r"}) {
            const std::string k2 = std::string(ws) + a + "=\"";
            p = s.find(k2, b);
            if (p != std::string::npos && p < e) break;
            p = std::string::npos;
        }
        if (p == std::string::npos) return "";
    }
    const size_t v = s.find('"', p) + 1;
    const size_t ve = s.find('"', v);
    if (ve == std::string::npos || ve > e) return "";
    if (found) *found = true;
    return s.substr(v, ve - v);
}
inline std::string Num(float f) {
    char b[32];
    snprintf(b, sizeof(b), "%.3f", f);
    return b;
}
}  // namespace detail

// in: the file's text. Returns the rewritten text (in unchanged when nothing applies).
inline std::string Transform(const std::string& in, const XformOptions& o, XformStats* st) {
    using namespace detail;
    XformStats s{};
    // preset starts: "<Name Type=" with Name starting "Player_"
    std::string out;
    out.reserve(in.size() + in.size() / 4 + 4096);
    size_t pos = 0;
    // OffsetByVelocity: set every OffsetLength to 0 (whole file, player presets and the common animal ones alike)
    std::string t = in;
    for (size_t p = t.find("<OffsetByVelocity"); p != std::string::npos; p = t.find("<OffsetByVelocity", p + 1)) {
        const size_t e = t.find('>', p);
        if (e == std::string::npos) break;
        const size_t a = t.find("OffsetLength=\"", p);
        if (a == std::string::npos || a > e) continue;
        const size_t v = a + 14, ve = t.find('"', v);
        if (ve == std::string::npos || ve > e) continue;
        if (t.compare(v, ve - v, "0") != 0) { t.replace(v, ve - v, "0"); ++s.velocity; }
    }
    // collect preset starts
    struct Start { size_t at; std::string name, type; };
    std::vector<Start> starts;
    for (size_t p = t.find('<'); p != std::string::npos; p = t.find('<', p + 1)) {
        if (p + 1 >= t.size() || !(isalpha((unsigned char)t[p + 1]) || t[p + 1] == '_')) continue;
        size_t n = p + 1;
        while (n < t.size() && (isalnum((unsigned char)t[n]) || t[n] == '_')) ++n;
        if (!StartsWith(t, n, " Type=\"")) continue;
        const size_t tv = n + 7, te = t.find('"', tv);
        if (te == std::string::npos) break;
        starts.push_back({p, t.substr(p + 1, n - p - 1), t.substr(tv, te - tv)});
    }
    const std::string lineEnd = t.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    for (size_t i = 0; i < starts.size(); ++i) {
        const Start& sp = starts[i];
        const size_t blockEnd = i + 1 < starts.size() ? starts[i + 1].at : t.size();
        out.append(t, pos, sp.at - pos);
        pos = sp.at;
        std::string block = t.substr(sp.at, blockEnd - sp.at);
        ++s.presets;
        const bool typeOk = sp.type == "TPS" || sp.type == "Aim" || sp.type == "CinematicLockOn" || sp.type == "TwoTargetLockOn";
        if (sp.name.rfind("Player_", 0) != 0 || !typeOk || Excluded(sp.name)) {
            ++s.skipped;
            out += block;
            pos = blockEnd;
            continue;
        }
        const size_t zi = block.find("<ZoomLevelInfo");
        if (zi == std::string::npos) { ++s.skipped; out += block; pos = blockEnd; continue; }
        bool changed = false;
        // the preset's own tag: never hide the character the camera sits in, 10 cm near plane
        {
            const size_t te = block.find('>');
            std::string add;
            bool f = false;
            Attr(block, 0, te, "DisableHidePivotActor", &f);
            if (!f) add += " DisableHidePivotActor=\"True\"";
            Attr(block, 0, te, "NearPlane", &f);
            if (!f) add += " NearPlane=\"0.1\"";
            Attr(block, 0, te, "OverlapCharacterHide", &f);
            if (!f) add += " OverlapCharacterHide=\"False\"";
            if (o.zoomDamp > 0.f) {   // fast zoom: replace the preset's own damp speeds, or add them
                char v[32];
                snprintf(v, sizeof(v), "%.1f", o.zoomDamp);
                for (const char* a : {"ZoomInDampSpeed", "ZoomOutDampSpeed"}) {
                    const std::string key = std::string(" ") + a + "=\"";
                    const size_t at = block.find(key);
                    if (at != std::string::npos && at < te) {
                        const size_t vb = at + key.size(), ve = block.find('"', vb);
                        if (ve != std::string::npos && ve < te && block.compare(vb, ve - vb, v) != 0) { block.replace(vb, ve - vb, v); changed = true; }
                    } else {
                        add += key + v + "\"";
                    }
                }
            }
            if (!add.empty()) {
                const size_t te2 = block.find('>');   // the damp speeds may have changed the tag's length
                const size_t ins = (te2 > 0 && block[te2 - 1] == '/') ? te2 - 1 : te2;
                block.insert(ins, add);
                changed = true;
            }
        }
        const size_t zi2 = block.find("<ZoomLevelInfo");
        const size_t zie = block.find('>', zi2);
        // level 0
        size_t l0 = block.find("<ZoomLevel Level=\"0\"", zie);
        std::string fov;
        bool haveFov = false;
        if (l0 != std::string::npos) {
            const size_t l0e = block.find("/>", l0);
            if (l0e != std::string::npos) {
                bool hasBone = false;
                Attr(block, l0, l0e, "PivotBoneName", &hasBone);
                if (hasBone) {
                    ++s.alreadyFp;   // a first-person preset mod is installed: its level 0 stays
                } else {
                    fov = Attr(block, l0, l0e, "Fov", &haveFov);
                    std::string nl = "<ZoomLevel Level=\"0\" ZoomDistance=\"0.0\" RightOffset=\"0.0\" UpOffset=\"" + Num(o.upOffset) +
                                     "\" PivotBoneName=\"" + o.bone + "\" MeshCutOffset=\"" + Num(o.meshCut) + "\" PivotFrontOffset=\"" +
                                     Num(o.frontOffset) + "\" InDoorZoomRatio=\"0.0\"" + (haveFov ? " Fov=\"" + fov + "\"" : std::string()) + "/>";
                    block.replace(l0, l0e + 2 - l0, nl);
                    ++s.levelsRewritten;
                    changed = true;
                }
            }
        } else {
            std::string nl = lineEnd + "<ZoomLevel Level=\"0\" ZoomDistance=\"0.0\" RightOffset=\"0.0\" UpOffset=\"" + Num(o.upOffset) +
                             "\" PivotBoneName=\"" + o.bone + "\" MeshCutOffset=\"" + Num(o.meshCut) + "\" PivotFrontOffset=\"" +
                             Num(o.frontOffset) + "\" InDoorZoomRatio=\"0.0\"/>";
            block.insert(zie + 1, nl);
            ++s.levelsAdded;
            changed = true;
        }
        if (o.initFirstPerson) {
            const size_t z = block.find("<ZoomLevelInfo");
            const size_t ze = block.find('>', z);
            bool f = false;
            Attr(block, z, ze, "InitLevel", &f);
            if (f) {
                const size_t a = block.find("InitLevel=\"", z) + 11, ae = block.find('"', a);
                block.replace(a, ae - a, "0");
            } else {
                block.insert(z + 14, " InitLevel=\"0\"");
            }
            changed = true;
        }
        if (changed) ++s.changed;
        out += block;
        pos = blockEnd;
    }
    out.append(t, pos, std::string::npos);
    if (st) *st = s;
    return out;
}

}  // namespace fppresets
