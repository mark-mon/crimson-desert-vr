// CDVR 1.1: first person and the third-person camera offsets (VR panel, Camera tab).
//
// First person in Crimson Desert comes from the game's own camera system. Its player camera presets
// (actionchart/xml/description/playercamerapreset.xml) give every gameplay camera - on foot, weapons drawn, bow aim,
// mounted, gliding, swimming, climbing, every playable character (Kliff, Damian, Oongka) - a list of zoom levels; a zoom
// level can pivot on a skeleton bone (PivotBoneName) with no orbit distance. The bundled first-person preset pack (from
// "Realistic First-Person Camera", tuned for VR) puts zoom level 0 of every gameplay preset on the "Bip01 Head" bone, so
// the engine itself keeps the camera in the head through every animation, attack, dodge, mount and character.
// What the mod adds:
//   * End / the panel switches first person: the game camera is zoomed all the way in (wheel reports, rawinput_hook)
//     and, when switched off, back out to a third-person distance; after a cutscene / scripted camera it is zoomed in
//     again (the game may reset the zoom there),
//   * the head-bone camera bobs with the animation (walk, run, attack): the vertical bob is filtered on the camera node
//     (FpBobFilter) - only the fast part, so climbing, jumping and stairs still move you at once,
//   * eye fine-tuning (FpOffset X / Y / Z) and the third-person offsets (CameraOffset X / Y / Z) on the camera node, in
//     the game camera's own axes - the render view, aim ray and culling all move with them.
#include "fp.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "camhook.h"
#include "fp_presets.h"
#include "config.h"
#include "log.h"
#include "rawinput_hook.h"
#include "stereo_render.h"
#include "vr_shared.h"
#include "vrkit_menu_core.h"

namespace fp {
namespace {
// zoom requests: the wanted state is applied once the panel is closed (toggling while the panel is open sends only the
// final change), one wheel notch every 30 ms / two game frames (the game reads one zoom step per notch only when they
// arrive over several frames - 1.2.0 sent them all at once and the game took them as one step). 1.3.2: 30 ms instead of
// 110 ms, and the built-in presets' zoom damp speeds are high (fp_presets_xform.h), so the switch is immediate.
bool g_applied = false;                   // the state the game was last zoomed to
int g_queue = 0;                          // notches still to send (+ = zoom in, in the game's own direction)
ULONGLONG g_lastNotch = 0;
int g_dir = 0;                            // wheel direction for zoom in: +1 wheel up, -1 wheel down (0 = from the config)
bool g_wasScripted = false;
ULONGLONG g_scriptedSince = 0;
// measurement: how far the game camera moved along its own forward axis during a zoom sequence (sign check)
SRWLOCK g_camLock = SRWLOCK_INIT;
float g_camPos[3] = {}, g_camQ[4] = {0, 0, 0, 1};
int16_t g_camSec[2] = {};
bool g_haveCam = false;
struct Measure { bool on = false; bool zoomIn = false; float pos[3]; float q[4]; int16_t sec[2]; int notches = 0; bool flipped = false; };
Measure g_meas;
// bob filter (game thread)
double g_fy = 0;                          // filtered height
int16_t g_fSec[2] = {};
bool g_fValid = false;
float g_lastDelta[3] = {};               // the adjustment of the last update (the right-eye pass reuses it)
LARGE_INTEGER g_lastT{};
long g_frames = 0, g_resets = 0;

int Dir() { if (!g_dir) g_dir = vr::g_config.fpZoomNotches < 0 ? -1 : 1; return g_dir; }
bool SnapCam(float p[3], float q[4], int16_t sec[2]) {
    AcquireSRWLockShared(&g_camLock);
    const bool ok = g_haveCam;
    memcpy(p, g_camPos, 12); memcpy(q, g_camQ, 16); memcpy(sec, g_camSec, 4);
    ReleaseSRWLockShared(&g_camLock);
    return ok;
}
void Queue(bool zoomIn, int notches, const char* why) {
    if (notches <= 0) return;
    g_queue += zoomIn ? notches : -notches;
    Measure m;
    m.zoomIn = zoomIn;
    m.notches = notches;
    m.flipped = g_meas.flipped;
    m.on = SnapCam(m.pos, m.q, m.sec);
    g_meas = m;
    LOG("First person: %d zoom step(s) %s queued (%s)", notches, zoomIn ? "in" : "out", why);
}
}  // namespace

bool Enabled() { return vr::g_config.firstPerson; }
bool Active() { return vr::g_config.firstPerson && !(vr::g_config.fpSuspendCutscenes && camhook::ScriptedCamera()); }

void Set(bool on, const char* why) {
    vr::g_config.firstPerson = on;
    g_fValid = false;
    LOG("First person %s (%s)%s", on ? "ON" : "off", why, vrkit::menu::core::IsOpen() ? " - the zoom is sent when the VR panel closes" : "");
}
void Toggle() { Set(!vr::g_config.firstPerson, "hotkey"); }
void Reassert() { if (vr::g_config.firstPerson) Queue(true, std::abs(vr::g_config.fpZoomNotches), "zoom in again"); }

void Frame() {
    const auto& c = vr::g_config;
    if (!stereo_render::GameplayReached()) return;
    static bool s_started = false;
    if (!s_started) {   // the game starts in third person; first person saved as on is applied like a switch
        s_started = true;
        // 1.3.5: first person is only ever turned on by its hotkey or the VR panel - every start is third person
        vr::g_config.firstPerson = false;
        g_applied = false;
    }
    // after a cutscene / scripted camera the game may have reset the zoom: zoom in again
    const bool scripted = camhook::ScriptedCamera();
    if (scripted && !g_wasScripted) g_scriptedSince = GetTickCount64();
    if (!scripted && g_wasScripted && c.firstPerson && g_applied && GetTickCount64() - g_scriptedSince > 1500)
        Queue(true, std::abs(c.fpZoomNotches), "back from a scripted camera");
    g_wasScripted = scripted;
    if (vrkit::menu::core::IsOpen()) return;   // the panel has the mouse: nothing is sent until it closes
    if (c.firstPerson != g_applied && g_queue == 0) {
        g_applied = c.firstPerson;
        Queue(g_applied, g_applied ? std::abs(c.fpZoomNotches) : c.fpZoomOutNotches, g_applied ? "first person on" : "first person off");
    }
    const ULONGLONG now = GetTickCount64();
    static unsigned long long s_lastNotchFrame = 0;
    const unsigned long long fr = vrs::PresentCount();
    if (g_queue != 0 && now - g_lastNotch >= 30 && fr >= s_lastNotchFrame + 2) {
        s_lastNotchFrame = fr;
        const int step = g_queue > 0 ? 1 : -1;
        if (rawinput::InjectWheel(step * Dir(), true)) g_queue -= step;
        g_lastNotch = now;
    }
    // 1 s after the last step: how far the camera moved along its forward axis (zoom in = forward)
    if (g_queue == 0 && g_meas.on && now - g_lastNotch > 1000) {
        g_meas.on = false;
        float p[3], q[4];
        int16_t sec[2];
        if (SnapCam(p, q, sec) && sec[0] == g_meas.sec[0] && sec[1] == g_meas.sec[1]) {
            const float d[3] = {p[0] - g_meas.pos[0], p[1] - g_meas.pos[1], p[2] - g_meas.pos[2]};
            float f[3];
            const float z[3] = {0, 0, 1};
            vrs::QuatRotate(g_meas.q, z, f);
            const float fwd = d[0] * f[0] + d[1] * f[1] + d[2] * f[2], dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            LOG("First person: zoom %s by %d step(s) moved the game camera %.2f m (%.2f m along its forward axis)",
                g_meas.zoomIn ? "in" : "out", g_meas.notches, dist, fwd);
            const bool wrongWay = g_meas.zoomIn ? fwd < -0.4f : fwd > 0.4f;
            if (wrongWay && !g_meas.flipped) {
                g_dir = -Dir();
                vr::g_config.fpZoomNotches = -vr::g_config.fpZoomNotches;
                LOG("First person: the wheel zooms the other way in this game setup - direction reversed (FpZoomNotches %d), sending again",
                    vr::g_config.fpZoomNotches);
                const bool in = g_meas.zoomIn;
                const int n = g_meas.notches * 2;
                g_meas.flipped = true;
                Queue(in, n, "direction corrected");
                g_meas.flipped = true;
            } else if (dist < 0.05f) {
                LOG("First person: the camera did not move - the game may not take mouse-wheel zoom here (menu, mount, cutscene?) or the "
                    "zoom is already at its end");
            }
        }
    }
}

// CameraApply (camhook.cpp), game thread: the adjustment for the gameplay camera node, world axes (sector-local units).
// pos / q: the controller's camera (before the head pose); sec: its sector. pass: stereo pass (-1 mono, 0 left, 1 right).
void NodeAdjust(const float pos[3], const float q[4], const int16_t sec[2], int pass, float out[3]) {
    const auto& c = vr::g_config;
    out[0] = out[1] = out[2] = 0.f;
    if (pass == 1) { memcpy(out, g_lastDelta, sizeof(g_lastDelta)); return; }   // the right eye: the same tick's adjustment
    AcquireSRWLockExclusive(&g_camLock);
    memcpy(g_camPos, pos, 12); memcpy(g_camQ, q, 16); memcpy(g_camSec, sec, 4);
    g_haveCam = true;
    ReleaseSRWLockExclusive(&g_camLock);
    const bool fpNow = Active();
    // offsets in the game camera's local axes: x right, y up, z FORWARD (the same frame the head pose goes into the
    // node with: OpenXR z is flipped there). 1.1.0 had z backwards (forward offsets moved the camera back).
    // First person and third person have their own independent offsets. The first-person eye offsets use the
    // camera's yaw only (the body's frame), so looking up / down does not swing the eye up / down around the head bone;
    // the third-person offsets use the full camera orientation (the orbit camera's own frame).
    const float lx = fpNow ? c.fpOffsetX : c.camOffsetX, ly = fpNow ? c.fpOffsetY : c.camOffsetY, lz = fpNow ? c.fpOffsetZ : c.camOffsetZ;
    if (lx != 0.f || ly != 0.f || lz != 0.f) {
        const float t[3] = {lx * c.worldScale, ly * c.worldScale, lz * c.worldScale};
        float w[3];
        if (fpNow) {
            const float z[3] = {0, 0, 1};
            float f[3];
            vrs::QuatRotate(q, z, f);
            const float yaw = atan2f(f[0], f[2]);
            const float qy[4] = {0.f, sinf(yaw * 0.5f), 0.f, cosf(yaw * 0.5f)};
            vrs::QuatRotate(qy, t, w);
        } else {
            vrs::QuatRotate(q, t, w);
        }
        out[0] += w[0]; out[1] += w[1]; out[2] += w[2];
    }
    // first person: the vertical head bob of the animation, filtered (only the fast part; big changes follow at once)
    LARGE_INTEGER now, fq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&fq);
    const double dt = g_lastT.QuadPart ? (double)(now.QuadPart - g_lastT.QuadPart) / (double)fq.QuadPart : 0.016;
    g_lastT = now;
    if (fpNow && c.fpBobFilter > 0.f) {
        const double y = pos[1];
        if (!g_fValid || sec[0] != g_fSec[0] || sec[1] != g_fSec[1] || fabs(y - g_fy) > 0.35 || dt > 0.25) {
            g_fy = y; g_fSec[0] = sec[0]; g_fSec[1] = sec[1]; g_fValid = true; ++g_resets;
        } else {
            const double tau = 0.02 + 0.16 * c.fpBobFilter;           // seconds: 0.02 .. 0.18
            g_fy += (y - g_fy) * (1.0 - exp(-dt / tau));
            const double lim = 0.06;                                 // never more than 6 cm behind the bone
            if (g_fy < y - lim) g_fy = y - lim;
            if (g_fy > y + lim) g_fy = y + lim;
        }
        out[1] += (float)(g_fy - y);
        ++g_frames;
    } else {
        g_fValid = false;
    }
    memcpy(g_lastDelta, out, sizeof(g_lastDelta));
}

const char* Status() {
    static char buf[64];
    snprintf(buf, sizeof(buf), "%s%s", !vr::g_config.firstPerson ? "3rd person" : Active() ? "1st person" : "1st person (cutscene)",
             g_queue ? " (zooming)" : "");
    return buf;
}

}  // namespace fp
