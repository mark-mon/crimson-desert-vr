#include "aim.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <cstring>

#include "config.h"
#include "log.h"
#include "stereo_render.h"
#include "vr_shared.h"
#include "vrkit_input.h"
#include "xr_screen.h"
#include "camhook.h"
#include "fp.h"
#include "rawinput_hook.h"
#include "vrkit_menu_core.h"

namespace aim {
namespace {

constexpr float kDeg = 0.01745329252f;

float Wrap(float a) {
    while (a > 180.f) a -= 360.f;
    while (a < -180.f) a += 360.f;
    return a;
}
// game camera axes (left-handed, +y up, +z forward), column vectors: yaw about +y (positive = to the right, +x),
// pitch about the camera's right axis (positive = up)
void Ry(float deg, float m[3][3]) {
    const float c = cosf(deg * kDeg), s = sinf(deg * kDeg);
    const float r[3][3] = {{c, 0, s}, {0, 1, 0}, {-s, 0, c}};
    memcpy(m, r, sizeof(r));
}
void Rx(float deg, float m[3][3]) {
    const float c = cosf(deg * kDeg), s = sinf(deg * kDeg);
    const float r[3][3] = {{1, 0, 0}, {0, c, s}, {0, -s, c}};  // (0,0,1) -> (0, sin, cos) (user Nov 22: was inverted)
    memcpy(m, r, sizeof(r));
}
void Mul(const float a[3][3], const float b[3][3], float o[3][3]) {
    float t[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
    memcpy(o, t, sizeof(t));
}
void Cam(float yaw, float pitch, float m[3][3]) {
    float y[3][3], p[3][3];
    Ry(yaw, y);
    Rx(pitch, p);
    Mul(y, p, m);
}

enum State { kIdle, kAim, kReturn };
// Decoupled pitch: the render reference never takes the game camera's pitch (only yaw); the view pitch is the head's
bool Decoupled();
inline float RefPitch(float gp) { return Decoupled() ? 0.f : gp; }
State g_state = kIdle;
float g_dyFixed = 0.f;              // yaw the game camera was turned by earlier aiming (kept)
float g_refYaw = 0, g_refPitch = 0; // render reference while aiming / returning
float g_gy = 0, g_gp = 0;           // last measured game camera
bool g_haveCam = false;
ULONGLONG g_returnStart = 0;
float g_D[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
std::atomic<int> g_force{-1};       // dev: -1 auto, 0 off, 1 on
std::atomic<float> g_testYaw{0}, g_testPitch{0};  // dev: a virtual head turn (the null HMD's head does not move)
float g_fovBase = 0.f;
int g_fovLow = 0, g_fovHigh = 0;
bool g_fovAim = false;
bool g_keyAim = false;
bool g_yawFolded = true;  // return phase: the yaw offset has been taken over
float g_iy = 0, g_ip = 0;  // integral of the error (deg * s): beats the game's stick dead zone at small errors
std::atomic<long> g_aims{0};
char g_status[160] = "off";
float g_lastErrY = 0, g_lastErrP = 0;
short g_lastRx = 0, g_lastRy = 0;

short Stick(float errDeg, float integ, float sign) {
    const auto& c = vr::g_config;
    if (fabsf(errDeg) < c.headAimDeadzoneDeg) return 0;
    float v = c.headAimGain * errDeg + c.headAimGainI * integ;  // stick units per degree (+ per degree-second)
    v += (errDeg > 0 ? 1.f : -1.f) * c.headAimStickMin;   // over the game's stick dead zone
    v *= sign;
    if (v > c.headAimStickMax) v = c.headAimStickMax;
    if (v < -c.headAimStickMax) v = -c.headAimStickMax;
    return (short)v;
}

// Head forward in the game camera's frame (OpenXR head pose -> game axes: z flipped)
bool HeadForward(float f[3]) {
    const vrs::HeadSample h = vrs::LatestHead();
    if (!h.valid) return false;
    float M[3][3];
    vrs::QuatToMat3(h.rel.q, M);
    // Mg = S M S, S = diag(1, 1, -1); forward = Mg * (0, 0, 1) = column 2 of Mg
    f[0] = -M[0][2];
    f[1] = -M[1][2];
    f[2] = M[2][2];
    if (g_testYaw.load() != 0.f || g_testPitch.load() != 0.f) {
        float t[3][3], v[3];
        Cam(g_testYaw.load(), g_testPitch.load(), t);
        for (int i = 0; i < 3; ++i) v[i] = t[i][0] * f[0] + t[i][1] * f[1] + t[i][2] * f[2];
        memcpy(f, v, sizeof(v));
    }
    return true;
}

std::atomic<bool> g_aimingNow{false};  // HeadInCamera path: DetectAim result of this frame

bool DetectAim(float fov) {
    const auto& c = vr::g_config;
    const int force = g_force.load();
    if (force >= 0) return force == 1;
    if (c.headAimTrigger == 1) {  // key: Q toggles the bow (user, Nov 22), or LT held on the pad; Esc / Tab clear
        static bool s_q = false;
        const bool q = (GetAsyncKeyState('Q') & 0x8000) != 0;
        DWORD fgPid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &fgPid);
        if (q && !s_q && fgPid == GetCurrentProcessId()) g_keyAim = !g_keyAim;
        s_q = q;
        if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) || (GetAsyncKeyState(VK_TAB) & 0x8000)) g_keyAim = false;
        // user Nov 25: gamepad too - head aim while the real pad's LT is held (released -> off)
        const bool lt = vrkit::input::LeftTriggerHeld();
        static bool s_lt = false;
        if (lt != s_lt) LOG("Head aim: LT %s", lt ? "held -> on" : "released -> off");
        s_lt = lt;
        return g_keyAim || lt;
    }
    // Crosshair (default): the bow's X crosshair at the HUD centre (test 051: the FOV does not change with the bow).
    // Always (3, user Nov 25: pick objects with the head): the HUD is aim-locked all the time (HudAimLock), the
    // precision-aim press still follows the bow's crosshair.
    if (c.headAimTrigger == 0 || c.headAimTrigger == 3) return xr::CrosshairVisible();
    // FOV zoom (headAimTrigger 2, kept for other cases): below the running base by >= 4 %
    if (fov <= 1.f) return false;
    if (g_fovBase <= 0.f) g_fovBase = fov;
    if (!g_fovAim) g_fovBase += (fov - g_fovBase) * 0.02f;  // slow base while not aiming
    const bool low = fov < g_fovBase * (1.f - c.headAimFovDrop);
    g_fovLow = low ? g_fovLow + 1 : 0;
    g_fovHigh = low ? 0 : g_fovHigh + 1;
    if (!g_fovAim && g_fovLow >= 3) g_fovAim = true;
    if (g_fovAim && g_fovHigh >= 6) g_fovAim = false;
    return g_fovAim;
}

void UpdateD() {
    // render camera reference: idle (game yaw - kept offset, game pitch), aiming (fixed reference), returning
    // (game yaw - kept offset, reference pitch while the game pitch is steered back)
    float ry = Wrap(g_gy - g_dyFixed), rp = RefPitch(g_gp);
    if (g_state == kAim) ry = g_refYaw, rp = g_refPitch;
    else if (g_state == kReturn) ry = g_yawFolded ? ry : g_refYaw, rp = g_refPitch;
    float g[3][3], r[3][3], gt[3][3];
    Cam(g_gy, g_gp, g);
    Cam(ry, rp, r);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) gt[i][j] = g[j][i];
    Mul(gt, r, g_D);
}


// ---- CDVR 1.1 head steering (first person / combat) --------------------------------------------------------------
bool g_steering = false;              // this aim phase is steering (not the bow)
bool g_steerNow = false;
int g_lastDevice = 0;                 // 1 pad stick, 2 mouse
float g_degPerCount = 0.f;            // learned mouse sensitivity (deg of game camera yaw per count)
float g_sentX = 0, g_sentY = 0;       // counts sent recently (decaying) / the camera's response to them
float g_respX = 0;
float g_prevGyOut = 0;
bool g_havePrevOut = false;

bool DetectAimRaw() { return xr::CrosshairVisible(); }   // the bow's crosshair: the bow path takes over

bool UserTurning() {
    const DWORD now = GetTickCount();
    const unsigned long rs = vrkit::input::LastRightStick();
    return rawinput::MsSinceUserMouseMove() < 120 || (rs && now - rs < 120);
}

bool SteerWanted(bool* pitch) {
    const auto& c = vr::g_config;
    *pitch = false;
    if (vrkit::menu::core::IsOpen() || camhook::ScriptedCamera()) return false;
    const bool fpOn = c.headAimFirstPerson && fp::Active();
    bool combat = false;
    if (c.headAimCombat) {
        const DWORD now = GetTickCount();
        const unsigned long pa = vrkit::input::LastPadAttack();
        const long holdMs = (long)(c.headAimCombatHold * 1000.f);
        combat = rawinput::MsSinceMouseAttack() < holdMs || (pa && (long)(now - pa) < holdMs);
    }
    *pitch = fpOn || (combat && c.headAimCombatPitch);
    return fpOn || combat;
}

// The steering output: the pad's right stick (closed loop with the stick's dead zone) or relative mouse counts
// (the sensitivity is learned from how far the game camera turned per count sent)
void Output(float ey, float ep, float iy, float ip, bool active) {
    const auto& c = vr::g_config;
    int dev = c.headAimDevice;
    if (dev == 0) {   // auto: the device the player used last (pad within 10 s and more recently than the mouse)
        const DWORD now = GetTickCount();
        const unsigned long pad = vrkit::input::LastPadActivity();
        LASTINPUTINFO li{sizeof(li)};
        const DWORD kbm = GetLastInputInfo(&li) ? li.dwTime : 0;
        dev = (pad && now - pad < 10000 && (int)(kbm - pad) < 2000) || !g_steering ? 1 : 2;
    }
    if (vrkit::menu::core::IsOpen()) active = false;   // the panel is open: nothing is injected (pad or mouse)
    short rx = 0, ry = 0;
    if (active && dev == 1) {
        rx = Stick(ey, iy, c.headAimSignX);
        ry = Stick(ep, ip, c.headAimSignY);
    }
    if (rx != g_lastRx || ry != g_lastRy) vrkit::input::AddRightStick(rx, ry);
    g_lastRx = rx, g_lastRy = ry;
    // mouse: learn deg per count from the response to what was sent (only while the player is not moving the mouse)
    if (g_degPerCount <= 0.f) g_degPerCount = c.headAimMouseDegPerCount;
    if (g_havePrevOut && g_lastDevice == 2 && fabsf(g_sentX) > 20.f) {
        g_respX += Wrap(g_gy - g_prevGyOut);
        if (fabsf(g_sentX) > 120.f) {
            const float est = g_respX / g_sentX * c.headAimSignX;
            if (est > 0.0005f && est < 2.f) g_degPerCount += (est - g_degPerCount) * 0.25f;
            g_sentX = g_respX = 0;
        }
    }
    g_prevGyOut = g_gy;
    g_havePrevOut = true;
    if (active && dev == 2) {
        const float rate = c.headAimSteerRate;
        auto counts = [&](float e) {
            if (fabsf(e) < c.headAimDeadzoneDeg) return 0;
            float v = e * rate / g_degPerCount;
            v = std::fmax(-400.f, std::fmin(400.f, v));
            return (int)lroundf(v);
        };
        const int mx = (int)(counts(ey) * c.headAimSignX), my = (int)(-counts(ep) * c.headAimSignY);   // mouse up = negative y
        if (mx || my) {
            rawinput::InjectMouseMove(mx, my);
            g_sentX = g_sentX * 0.9f + (float)mx;
            g_respX *= 0.9f;
        }
    } else {
        g_sentX = g_respX = 0;
    }
    g_lastDevice = active ? dev : 0;
}

// Precision aim (user: Ctrl while the bow is drawn turns the aim assist off): one Ctrl press shortly after aiming starts
ULONGLONG g_ctrlAt = 0;
void SendCtrl() {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wScan = in[1].ki.wScan = 0x1D;  // left Ctrl (scan code)
    in[0].ki.dwFlags = KEYEVENTF_SCANCODE;
    in[1].ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
    SendInput(1, &in[0], sizeof(INPUT));
    Sleep(120);
    SendInput(1, &in[1], sizeof(INPUT));
}

// cutscene / scripted cameras keep their own pitch (they are filmed that way)
bool Decoupled() { return vr::g_config.decoupledPitch && !camhook::ScriptedCamera(); }

}  // namespace

void OnGameCamera(float yawDeg, float pitchDeg, float fovYDeg) {
    const auto& c = vr::g_config;
    // HeadInCamera: the render view already carries the head through the camera node, so the game's own camera
    // (before the head) is taken from the node hook; otherwise from the view (which is the game camera here)
    const bool node = camhook::HeadInCameraActive();
    {
        float ny = 0, np = 0;
        if (node && camhook::NodeGameCamera(&ny, &np)) yawDeg = ny, pitchDeg = np;
    }
    const float prevGy = g_gy, prevGp = g_gp;
    const bool hadCam = g_haveCam;
    g_gy = yawDeg;
    g_gp = pitchDeg;
    g_haveCam = true;
    const bool modeOk = c.vrOutput && c.vrMode >= 1 && c.vrMode != 3;
    const bool enabled = c.headAim && modeOk;
    bool steerPitch = false;
    const bool steer = enabled && SteerWanted(&steerPitch);
    g_steerNow = steer;
    if (node) {
        // bow with the head in the camera node: only the precision-aim press (no steering needed, the node aims)
        static bool s_was = false;
        static ULONGLONG s_check = 0;
        static int s_step = 0, s_tries = 0;
        static ULONGLONG s_settleUntil = 0;
        const bool aiming = enabled && DetectAim(fovYDeg);
        g_aimingNow.store(aiming, std::memory_order_relaxed);
        if (aiming && !s_was && c.headAimPrecision && !s_step) s_check = GetTickCount64() + 500, s_step = 1, s_tries = 0, s_settleUntil = GetTickCount64() + 2000;
        if (!aiming && s_step != 2) s_step = 0;
        s_was = aiming;
        if (s_step && GetTickCount64() >= s_check) {
            // user log Nov 23 (build 15): presses at aim FOV 44.5 (the zoom still coming in) were ignored; test 095:
            // a press at 44.5 failed, at 45.0 it worked -> wait until the aim zoom has settled (>= 44.8) or 1.5 s
            if (s_step == 1 && aiming && fovYDeg > 40.f && fovYDeg < 44.8f && GetTickCount64() < s_settleUntil) {
                s_check = GetTickCount64() + 100;
            } else if (s_step == 1 && aiming && fovYDeg > 40.f) {
                s_settleUntil = 0;
                LASTINPUTINFO li{sizeof(li)};
                const DWORD now = GetTickCount(), kbm = GetLastInputInfo(&li) ? li.dwTime : 0, pad = vrkit::input::LastPadActivity();
                // user log Nov 23: "keyboard/mouse 0 ms ago" while playing on the pad (something else feeds Windows input) -> the
                // pad wins whenever it was used in the last 10 s, unless the keyboard / mouse was used more than 2 s later
                const bool usePad = pad && now - pad < 10000 && (int)(kbm - pad) < 2000;
                const bool pressPad = s_tries < 2 ? usePad : !usePad;  // two tries with the device in use, then the other one
                if (pressPad) vrkit::input::Inject(0x0040 /* XINPUT_GAMEPAD_LEFT_THUMB */, 120);
                else if (HANDLE th = CreateThread(nullptr, 0, [](void*) -> DWORD { SendCtrl(); return 0; }, nullptr, 0, nullptr)) CloseHandle(th);  // not on the game thread (120 ms hold)
                LOG("Head aim: aim FOV %.1f -> %s pressed for precision aim (pad last used %ld ms ago, keyboard/mouse %ld ms ago)", fovYDeg,
                    pressPad ? "pad L3" : "Ctrl", pad ? (long)(now - pad) : -1L, kbm ? (long)(now - kbm) : -1L);
                ++s_tries;
                s_step = 2;
                s_check = GetTickCount64() + 900;  // a late-registered press must not be followed by a second one too soon
            } else if (s_step == 2) {
                const bool on = fovYDeg <= 40.f;
                LOG("Head aim: precision aim %s (aim FOV %.1f%s)", on ? "on" : "did not engage", fovYDeg, aiming ? "" : ", crosshair not seen now");
                s_step = (!on && aiming && s_tries < 3) ? 1 : 0;  // retries: same device, then the other device
                s_check = GetTickCount64() + 300;
            } else {
                if (s_step == 1 && aiming) LOG("Head aim: precision aim already on (aim FOV %.1f)", fovYDeg);
                s_step = 0;
                s_settleUntil = 0;
            }
        }
        if (!steer && g_state == kIdle) {   // nothing to steer: the node carries the head, the game camera stays
            Output(0, 0, 0, 0, false);
            if (!c.headAim) g_dyFixed = 0;
            UpdateD();
            return;
        }
    }
    const bool want = enabled && (steer || (!node && DetectAim(fovYDeg)));
    if (want && g_state != kAim) {
        g_refYaw = (g_state == kReturn && !g_yawFolded) ? g_refYaw : Wrap(g_gy - g_dyFixed);
        g_refPitch = (g_state == kReturn) ? g_refPitch : RefPitch(g_gp);
        g_yawFolded = true;
        g_state = kAim;
        g_steering = steer;
        g_iy = g_ip = 0;
        ++g_aims;
        LOG("Head aim: %s on (game camera yaw %.1f pitch %.1f fov %.1f)", steer ? "steering" : "bow aim", g_gy, g_gp, fovYDeg);
        if (c.headAimPrecision && !steer && g_force.load() < 0) g_ctrlAt = GetTickCount64() + 200;
    } else if (!want && g_state == kAim) {
        g_state = kReturn;
        g_yawFolded = false;
        g_returnStart = GetTickCount64();
        LOG("Head aim: off (game camera %.1f deg yaw, %.1f pitch from the view; waiting for it to settle)", Wrap(g_gy - g_refYaw), Wrap(g_gp - g_refPitch));
    }
    if (g_state == kAim) g_steering = steer && !DetectAimRaw();
    if (g_ctrlAt && GetTickCount64() >= g_ctrlAt) {
        g_ctrlAt = 0;
        if (g_state == kAim) {
            vrkit::input::Inject(0x0040 /* XINPUT_GAMEPAD_LEFT_THUMB */, 120);
            LOG("Head aim: L3 pressed on the pad (precision aim, no aim assist)");
        }
    }
    float ey = 0, ep = 0;
    bool active = false;
    if (g_state == kAim) {
        // steering (first person / combat): the player's own turning moves the reference with it, so the mouse and
        // the right stick keep working; while the player turns, nothing is injected
        const bool userTurning = g_steering && hadCam && UserTurning();
        if (userTurning) {
            g_refYaw = Wrap(g_refYaw + Wrap(g_gy - prevGy));
            if (!Decoupled()) g_refPitch += g_gp - prevGp;
            g_iy = g_ip = 0;
        }
        float hf[3];
        if (!userTurning && HeadForward(hf)) {
            float rm[3][3], w[3];
            Cam(g_refYaw, g_refPitch, rm);
            for (int i = 0; i < 3; ++i) w[i] = rm[i][0] * hf[0] + rm[i][1] * hf[1] + rm[i][2] * hf[2];
            float ty = atan2f(w[0], w[2]) / kDeg, tp = asinf(w[1] < -1 ? -1 : w[1] > 1 ? 1 : w[1]) / kDeg;
            if (tp > 75.f) tp = 75.f;
            if (tp < -75.f) tp = -75.f;
            ey = Wrap(ty - g_gy);
            ep = (g_steering && !steerPitch) ? 0.f : tp - g_gp;
            active = true;
        }
        g_lastErrY = ey, g_lastErrP = ep;
    } else if (g_state == kReturn) {
        // test 053: when the bow goes down the game itself swings its camera back to where it was before aiming.
        // The render reference stays fixed while that happens (no view jump); after 0.8 s the yaw difference left
        // is kept (dYaw), then the pitch is steered back if the game did not do it.
        const ULONGLONG t = GetTickCount64() - g_returnStart;
        g_lastErrY = 0;
        g_lastErrP = g_refPitch - g_gp;
        if (t >= 800 && !g_yawFolded) {
            g_dyFixed = Wrap(g_gy - g_refYaw);
            g_yawFolded = true;
            LOG("Head aim: settled after aiming (game camera %.1f deg from the view in yaw, %.1f in pitch)", g_dyFixed, -g_lastErrP);
        }
        if (Decoupled()) g_lastErrP = 0.f;   // decoupled pitch: the game camera's pitch is left where the player put it
        if (g_yawFolded) ep = g_lastErrP, active = ep != 0.f;
        if ((g_yawFolded && fabsf(g_lastErrP) < 0.5f) || t > 2000 || !enabled) {
            if (!g_yawFolded) g_dyFixed = Wrap(g_gy - g_refYaw);
            g_yawFolded = true;
            g_state = kIdle;
            active = false;
        }
    }
    if (!enabled && g_state != kIdle) g_state = kIdle, active = false;
    {
        static ULONGLONG s_t = 0;
        const ULONGLONG now = GetTickCount64();
        const float dt = s_t ? (float)(now - s_t) * 0.001f : 0.f;
        s_t = now;
        auto integ = [&](float& i, float e) {
            if (!active || fabsf(e) < c.headAimDeadzoneDeg || dt > 0.1f) i = 0;
            else i = std::fmax(-20.f, std::fmin(20.f, i + e * dt));
        };
        integ(g_iy, ey);
        integ(g_ip, ep);
    }
    Output(ey, ep, g_iy, g_ip, active);
    if (!c.headAim) g_dyFixed = 0;
    UpdateD();
    static ULONGLONG s_log = 0;
    if (g_state == kAim && GetTickCount64() - s_log > 1000) {
        s_log = GetTickCount64();
        LOG("Head aim: %s error yaw %.2f pitch %.2f via %s (game %.1f %.1f)", g_steering ? "steering" : "bow", ey, ep,
            g_lastDevice == 2 ? "mouse" : "pad stick", g_gy, g_gp);
    }
}

void RenderOffset(float D[3][3]) { memcpy(D, g_D, sizeof(g_D)); }

// D as a quaternion (x y z w, the same axes as the game camera's local frame) for the camera node
void RenderOffsetQuat(float q[4]) {
    const float (&m)[3][3] = g_D;
    const float tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.f) {
        const float s = sqrtf(tr + 1.f) * 2.f;
        q[3] = 0.25f * s; q[0] = (m[2][1] - m[1][2]) / s; q[1] = (m[0][2] - m[2][0]) / s; q[2] = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const float s = sqrtf(1.f + m[0][0] - m[1][1] - m[2][2]) * 2.f;
        q[3] = (m[2][1] - m[1][2]) / s; q[0] = 0.25f * s; q[1] = (m[0][1] + m[1][0]) / s; q[2] = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        const float s = sqrtf(1.f + m[1][1] - m[0][0] - m[2][2]) * 2.f;
        q[3] = (m[0][2] - m[2][0]) / s; q[0] = (m[0][1] + m[1][0]) / s; q[1] = 0.25f * s; q[2] = (m[1][2] + m[2][1]) / s;
    } else {
        const float s = sqrtf(1.f + m[2][2] - m[0][0] - m[1][1]) * 2.f;
        q[3] = (m[1][0] - m[0][1]) / s; q[0] = (m[0][2] + m[2][0]) / s; q[1] = (m[1][2] + m[2][1]) / s; q[2] = 0.25f * s;
    }
}
bool RenderOffsetIdentity() { return fabsf(g_D[0][0] - 1.f) < 1e-6f && fabsf(g_D[1][1] - 1.f) < 1e-6f && fabsf(g_D[2][2] - 1.f) < 1e-6f; }
bool Steering() { return g_state == kAim && g_steering; }

// Camera node (game thread, CameraApply): the render reference for the game camera of THIS call (gy / gp measured
// from its own orientation), the same rule as UpdateD - so the node never uses a one-frame-old offset while the
// steering turns the camera. false: no offset (the node uses the game camera itself).
bool NodeReference(float gy, float gp, float* ry, float* rp) {
    float y = Wrap(gy - g_dyFixed), p = RefPitch(gp);
    if (g_state == kAim) y = g_refYaw, p = g_refPitch;
    else if (g_state == kReturn) y = g_yawFolded ? y : g_refYaw, p = g_refPitch;
    *ry = y, *rp = p;
    return fabsf(Wrap(y - gy)) > 1e-3f || fabsf(p - gp) > 1e-3f;
}

bool Active() { return g_state == kAim && (!camhook::HeadInCameraActive() || g_steering); }

bool HudAimLock() {
    const int t = vr::g_config.headAimTrigger;
    if (t == 3) return true;
    if (t == 1) return g_aimingNow.load(std::memory_order_relaxed);
    return xr::CrosshairVisible();
}

const char* Status() {
    snprintf(g_status, sizeof(g_status), "%s%s, %ld aims, yaw kept %.1f", !vr::g_config.headAim ? "off" : g_state == kAim ? (g_steering ? "STEERING" : "AIMING") : g_state == kReturn ? "returning" : g_steerNow ? "steering" : "ready",
             g_force.load() >= 0 ? " (forced)" : "", g_aims.load(), g_dyFixed);
    return g_status;
}

void Install() {
    HANDLE t = CreateThread(nullptr, 0, [](void*) -> DWORD {
        const std::wstring trig = vr::g_gameDir + L"\\cdvr_aim.trigger";
        for (;;) {
            Sleep(250);
            if (GetFileAttributesW(trig.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            char buf[32] = {};
            if (FILE* f = _wfopen(trig.c_str(), L"r")) { fgets(buf, sizeof(buf), f); fclose(f); }
            DeleteFileW(trig.c_str());
            float ty = 0, tp = 0;
            if (buf[0] == 'l' && buf[1] == 't') {  // "lt1" / "lt0": simulate the pad's LT held (test PC, no pad)
                vrkit::input::DevLeftTrigger(buf[2] == '1');
                LOG("Head aim: dev LT %s", buf[2] == '1' ? "held" : "released");
                continue;
            }
            if (buf[0] == 'n') {  // "n0" / "n1" / "n-" (config) / "nt yaw pitch" (fixed camera-node turn)
                if (buf[1] == 't') {
                    sscanf(buf + 2, "%f %f", &ty, &tp);
                    camhook::NodeDev(-2, ty, tp);
                } else if (buf[1] == 'd') {  // "nd<microseconds>": held frame dt
                    vr::g_config.heldFrameDt = (float)atof(buf + 2) * 1e-6f;
                    LOG("STEREO: dev: held frame dt %.6f s", vr::g_config.heldFrameDt);
                } else if (buf[1] == 'h') {  // "nh0" / "nh1": timer field hold on held frames
                    vr::g_config.holdTimerFields = buf[2] == '1';
                    LOG("STEREO: dev: timer field hold %d", (int)vr::g_config.holdTimerFields);
                } else if (buf[1] == 'f') {  // "nf<deg>": culling FOV (game camera node FOV), -1 = config
                    camhook::CullFovDev((float)atof(buf + 2));
                } else if (buf[1] == 'm') {  // "nm<dist> <deg>": game-camera check limits
                    float d = 0.5f, a = 2.f;
                    sscanf_s(buf + 2, "%f %f", &d, &a);
                    camhook::DetectLimits(d, a);
                } else if (buf[1] == 'a') {  // "na0" / "na1" / "na-": cutscene head at the source
                    camhook::SourceHeadDev(buf[2] == '-' ? -1 : buf[2] == '1' ? 1 : 0);
                } else if (buf[1] == 'c') {  // "nc0" / "nc1" / "nc-": ScriptedEyeFix
                    camhook::ScriptFixDev(buf[2] == '-' ? -1 : buf[2] == '1' ? 1 : 0);
                } else if (buf[1] == 'e') {  // "ne0" / "ne1" / "ne-": EyeInNode
                    camhook::EyeNodeDev(buf[2] == '-' ? -1 : buf[2] == '1' ? 1 : 0);
                } else if (buf[1] == 's') {  // "ns0" / "ns1" / "ns-": CameraSync
                    camhook::CamSyncDev(buf[2] == '-' ? -1 : buf[2] == '1' ? 1 : 0);
                } else if (buf[1] == 'k') {  // "nk0" / "nk1": restore right after the call / keep until it comes back
                    vr::g_config.headInCameraKeep = buf[2] == '1';
                    camhook::NodeDev(-2, 0, 0);
                } else {
                    camhook::NodeDev(buf[1] == '1' ? 1 : buf[1] == '0' ? 0 : -1, 0, 0);
                }
                continue;
            }
            if (sscanf(buf, "t %f %f", &ty, &tp) >= 1) {
                g_testYaw = ty, g_testPitch = tp;
                LOG("Head aim: dev virtual head turn yaw %.1f pitch %.1f", ty, tp);
                continue;
            }
            g_force = buf[0] == '1' ? 1 : buf[0] == '0' ? 0 : -1;
            LOG("Head aim: dev trigger -> %s", g_force.load() == 1 ? "forced on" : g_force.load() == 0 ? "forced off" : "auto");
        }
    }, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}  // namespace aim
