// CDVR: the game camera hook (Crimson Desert, found in tests 008 / 009).
// The per-frame function exe+0x4150980 (build 26776744) calls the main view getter
//   GetMainViewProj(rcx = scene/renderer, rdx = float view[16] out, r8 = float proj[16] out, r9 = camera object)
// (exe+0x3C4B490) with two identity matrices on its stack; the results are the game camera seen in memory:
// view = row-vector world->camera (columns = camera axes), proj = reversed-Z infinite, near 0.2.
// Found by signature (no fixed offsets): the getter's prologue, else its call site in the per-frame function.
// Stage 2 test: cdvr_camyaw.trigger (degrees) rotates the returned view matrix by that yaw - does the picture turn?
#include "camhook.h"
#include "fast_view.h"
#include "recon_view.h"
#include "jitprobe.h"
#include "compat.h"
#include "jittersync.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "aim.h"
#include "fp.h"
#include <vector>

#include "MinHook.h"
#include "config.h"
#include "log.h"
#include "vr_shared.h"
#include "stereo_render.h"
#include "render_features.h"
#include "stackdump.h"
#include <intrin.h>

namespace camhook {
namespace {

using GetViewProj_t = void*(__fastcall*)(void*, float*, float*, void*);
GetViewProj_t o_GetViewProj = nullptr;
uintptr_t g_target = 0;
uintptr_t g_mainRet = 0;   // return address of the main view's call (per-frame function): only that view follows the head
std::atomic<long> g_mainCalls{0}, g_hmdApplied{0};
std::atomic<long> g_calls{0};
std::atomic<float> g_yawDeg{0.f};
uintptr_t g_cullSites[8] = {};
std::atomic<int> g_nCull{0};
float g_lastView[16], g_lastProj[16];
std::atomic<bool> g_haveLast{false};
std::atomic<bool> g_loggedStereo{false};
std::atomic<int> g_flashReq{0};            // frames left to flash
std::atomic<bool> g_sitesOn{false};         // dev: cdvr_camsites.trigger -> per-call-site histogram for 2 s
struct SiteRec { uintptr_t ret; long n; float fwd[3], pos[3], sx, sy; };
SiteRec g_sites[32];
int g_nSites = 0;
SRWLOCK g_siteLock = SRWLOCK_INIT;            // dev: cdvr_flash.trigger -> next main update turned 180 deg (one frame)
std::atomic<long long> g_flashPresent{-1};
int g_flashN = 1;
int g_flashStride = 1;
uintptr_t g_flashSite = 0;  // dev: flash calls returning here (0 = the main call)
std::atomic<bool> g_noProj{false};  // dev: cdvr_noproj.trigger "1" -> keep the game projection  // present count when the flashed camera was built

// "48 8B C4 ?? ..." with "??" wildcards -> bytes + mask
bool ParsePattern(const char* s, std::vector<uint8_t>& b, std::vector<bool>& m) {
    while (*s) {
        while (*s == ' ') ++s;
        if (!*s) break;
        if (s[0] == '?') { b.push_back(0); m.push_back(false); s += (s[1] == '?') ? 2 : 1; continue; }
        unsigned v = 0;
        if (sscanf_s(s, "%2x", &v) != 1) return false;
        b.push_back((uint8_t)v);
        m.push_back(true);
        s += 2;
    }
    return !b.empty();
}

// All matches of a pattern in the exe's executable sections (read with ReadProcessMemory: the copy protection
// kills the process on any access violation).
// Start of the function that contains `addr`, from the exe's exception table (x64 unwind data: every non-leaf
// function has an entry; chained entries of split functions are followed back to the primary one). Survives game
// updates that change prologues or the distance from a signature to the function start. 0 if not found.
uintptr_t FunctionStart(uintptr_t addr) {
    DWORD64 imageBase = 0;
    PRUNTIME_FUNCTION f = RtlLookupFunctionEntry((DWORD64)addr, &imageBase, nullptr);
    for (int guard = 0; f && guard < 16; ++guard) {
        const uint8_t* ui = (const uint8_t*)(imageBase + f->UnwindData);
        if (!((ui[0] >> 3) & 0x4)) return (uintptr_t)(imageBase + f->BeginAddress);   // not UNW_FLAG_CHAININFO
        const uint8_t count = ui[2];
        f = (PRUNTIME_FUNCTION)(ui + 4 + ((count + 1) & ~1) * 2);                     // chained parent entry
    }
    // fallback: int3 padding before a 16-byte aligned address, within 0x800 bytes back
    uint8_t buf[0x800];
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (void*)(addr - sizeof(buf)), buf, sizeof(buf), &got)) return 0;
    for (int i = (int)sizeof(buf) - 1; i > 0; --i) {
        const uintptr_t a = addr - sizeof(buf) + i;
        if ((a & 15) == 0 && buf[i - 1] == 0xCC && buf[i] != 0xCC) return a;
    }
    return 0;
}

std::vector<uintptr_t> FindAll(const char* pattern, size_t maxHits = 4) {
    std::vector<uint8_t> pb;
    std::vector<bool> pm;
    std::vector<uintptr_t> out;
    if (!ParsePattern(pattern, pb, pm)) return out;
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    const size_t chunk = 1 << 20, n = pb.size();
    std::vector<uint8_t> buf(chunk + n);
    for (int s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
        if (!(sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* p0 = base + sec[s].VirtualAddress;
        const size_t size = sec[s].Misc.VirtualSize;
        for (size_t off = 0; off < size; off += chunk) {
            const size_t len = (size - off < chunk + n) ? size - off : chunk + n;
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), p0 + off, buf.data(), len, &got) || got != len) continue;
            for (size_t i = 0; i + n <= len && i < chunk; ++i) {
                if (buf[i] != pb[0]) continue;
                size_t k = 1;
                while (k < n && (!pm[k] || buf[i + k] == pb[k])) ++k;
                if (k == n) {
                    out.push_back((uintptr_t)(p0 + off + i));
                    if (out.size() >= maxHits) return out;
                }
            }
        }
    }
    return out;
}

void Mul(const float* a, const float* b, float* o) {  // row-major 4x4, o = a * b
    float t[16];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            t[r * 4 + c] = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] + a[r * 4 + 2] * b[2 * 4 + c] +
                           a[r * 4 + 3] * b[3 * 4 + c];
    memcpy(o, t, sizeof(t));
}

// VRMode Mono / Native: the main view follows the headset.
// Game camera space is LEFT-handed (x right, y up, +z forward: projection [2][3] = +1); OpenXR is right-handed with
// -z forward, so the head pose is mirrored in z: Mg = S M S, tg = S p (S = diag(1, 1, -1)).
// Row-vector view V (world -> camera); head H in camera space: V' = V * T(-tg) * Mg  (rows a -> a Mg, row 3 - tg Mg).
// Projection: symmetric, covering the headset's field of view (union of both eyes in Mono).
thread_local float t_posOff[3] = {0, 0, 0};
thread_local bool t_posPending = false;
inline float tg0(const float* t, const float* v, int r) { return t[0] * v[r * 4 + 0] + t[1] * v[r * 4 + 1] + t[2] * v[r * 4 + 2]; }

// Camera world position (transform struct: +0x1C float x, y, z local to the sector at +0x28 / +0x2A int16).
using CamPos_t = void*(__fastcall*)(void*, uint8_t*);
CamPos_t o_CamPos = nullptr;
uintptr_t g_posRet = 0;
std::atomic<long> g_posApplied{0};
std::atomic<long> g_nodeCalls{0}, g_nodeApplied{0};
// User Nov 24: the title -> game "dream tunnel" sequence was head-locked: its render camera is not the gameplay
// camera node (a scripted camera), so the head we put into the node never reached the picture and the render view
// added only the eye offsets. The render camera's position is compared with the node's (Hk_CamPos); when they differ
// the render view applies the full head itself.
float g_nodePos[3] = {};
float g_nodeQ[4] = {0, 0, 0, 1};  // orientation CameraApply wrote (head included)
// detection stats (user Nov 26: close cutscene / dialogue cameras within 2 m were taken for the game camera -> head-locked)
float g_detMaxDist = 0.5f, g_detMaxAngle = 2.0f;  // dev: cdvr_aim.trigger "nm<dist> <deg>"
float g_matchMaxD = 0, g_matchMaxA = 0, g_missMinD = 1e9f, g_missMinA = 1e9f; long g_matchN = 0, g_missN = 0, g_missOrient = 0;
ULONGLONG g_detLogAt = 0;
int16_t g_nodeSec[2] = {};
std::atomic<bool> g_nodeRendered{true};
int g_nodeMatchRun = 0, g_nodeMissRun = 0;

// User Nov 25: in cinematics the ground was at the wrong depth again (the same as before EyeInNode). In gameplay the
// terrain reads the camera node's position, which now carries the eye offset; a scripted / cutscene camera is not the
// node, so only the render view's own read (g_posRet) got the eye offset and every other read of that camera
// (terrain, ...) got the centre. While the camera is scripted, every GetCamTransform of the rendered camera object gets
// the current eye's offset too (ScriptedEyeFix; dev cdvr_aim.trigger "nc0|nc1|nc-").
std::atomic<void*> g_renderCamObj{nullptr};
std::atomic<bool> g_srcActive{false};  // cutscene head at the source carries head + eye this frame (no render-view head, no ScriptedEyeFix)
float g_offByEye[2][3] = {};
thread_local int t_posEye = -1;
std::atomic<int> g_scriptFixDev{-1};
struct ExtraSite { uintptr_t ret; long n; bool mainThread; };
ExtraSite g_extra[16] = {};
SRWLOCK g_extraLock = SRWLOCK_INIT;
std::atomic<long> g_extraTotal{0};
DWORD g_mainTid = 0;
bool ScriptFixWanted() { const int d = g_scriptFixDev.load(); return d >= 0 ? d == 1 : vr::g_config.scriptedEyeFix; }

void* __fastcall Hk_CamPos(void* cam, uint8_t* out) {
    void* r = o_CamPos(cam, out);
    if (out && cam && !(t_posPending && (uintptr_t)_ReturnAddress() == g_posRet) && cam == g_renderCamObj.load(std::memory_order_relaxed) &&
        !g_nodeRendered.load(std::memory_order_relaxed) && ScriptFixWanted() && !g_srcActive.load(std::memory_order_relaxed)) {
        const int e = stereo_render::SyncPass();
        if (e == 0 || e == 1) {
            float* p = reinterpret_cast<float*>(out + 0x1C);
            for (int i = 0; i < 3; ++i) p[i] += g_offByEye[e][i];
            g_extraTotal.fetch_add(1, std::memory_order_relaxed);
            const uintptr_t ra = (uintptr_t)_ReturnAddress();
            AcquireSRWLockExclusive(&g_extraLock);
            int k = 0;
            while (k < 16 && g_extra[k].ret && g_extra[k].ret != ra) ++k;
            if (k < 16) { if (!g_extra[k].ret) g_extra[k] = {ra, 0, GetCurrentThreadId() == g_mainTid}; ++g_extra[k].n; }
            ReleaseSRWLockExclusive(&g_extraLock);
        }
    }
    if (t_posPending && (uintptr_t)_ReturnAddress() == g_posRet && out) {
        t_posPending = false;
        g_renderCamObj = cam;
        g_mainTid = GetCurrentThreadId();
        if (t_posEye == 0 || t_posEye == 1) memcpy(g_offByEye[t_posEye], t_posOff, sizeof(t_posOff));
        float* p = reinterpret_cast<float*>(out + 0x1C);
        if (g_nodeApplied.load(std::memory_order_relaxed) > 0) {  // is the rendered camera the node we put the head into?
            int16_t sec[2];
            memcpy(sec, out + 0x28, 4);
            const float dx = p[0] - g_nodePos[0], dy = p[1] - g_nodePos[1], dz = p[2] - g_nodePos[2];
            // position AND orientation (user Nov 26): a cutscene camera < 2 m from the node used to count as the node
            float rq[4];
            memcpy(rq, out + 0x0C, 16);
            const float dq = fabsf(rq[0] * g_nodeQ[0] + rq[1] * g_nodeQ[1] + rq[2] * g_nodeQ[2] + rq[3] * g_nodeQ[3]);
            const float ang = 2.f * acosf(dq > 1.f ? 1.f : dq) * 57.29578f;
            const float dist = sqrtf(dx * dx + dy * dy + dz * dz);
            const bool sameSec = sec[0] == g_nodeSec[0] && sec[1] == g_nodeSec[1];
            const bool match = sameSec && dist < g_detMaxDist && ang < g_detMaxAngle;
            if (match) { ++g_matchN; if (dist > g_matchMaxD) g_matchMaxD = dist; if (ang > g_matchMaxA) g_matchMaxA = ang; }
            else { ++g_missN; if (sameSec && dist < g_detMaxDist) ++g_missOrient;
                   if (sameSec && dist < g_missMinD) g_missMinD = dist; if (sameSec && ang < g_missMinA) g_missMinA = ang; }
            if (GetTickCount64() - g_detLogAt > 10000) {
                g_detLogAt = GetTickCount64();
                LOG("camhook: game-camera check (10 s): %ld match (max %.3f m, %.2f deg), %ld not (closest %.3f m, %.2f deg; %ld by direction only)",
                    g_matchN, g_matchMaxD, g_matchMaxA, g_missN, g_missMinD < 1e8f ? g_missMinD : -1.f, g_missMinA < 1e8f ? g_missMinA : -1.f, g_missOrient);
                g_matchMaxD = g_matchMaxA = 0; g_missMinD = g_missMinA = 1e9f; g_matchN = g_missN = g_missOrient = 0;
            }
            if (match) { g_nodeMissRun = 0; if (++g_nodeMatchRun == 3 && !g_nodeRendered.exchange(true))
                    LOG("camhook: the render camera is the game camera again -> head via the camera node"); }
            else { g_nodeMatchRun = 0; if (++g_nodeMissRun == 3 && g_nodeRendered.exchange(false))
                    LOG("camhook: the render camera is not the game camera (scripted / cutscene camera, %.1f m away) -> head applied in the render view",
                        sqrtf(dx * dx + dy * dy + dz * dz)); }
        }
        for (int i = 0; i < 3; ++i) p[i] += t_posOff[i];
        if (g_posApplied.fetch_add(1) == 0)
            LOG("camhook: eye / head offset applied to the render camera position (%.3f %.3f %.3f m)", t_posOff[0], t_posOff[1], t_posOff[2]);
    }
    return r;
}

// The game's own camera for this update (before the head pose): yaw / pitch of its forward axis, vertical FOV.
// Head aim (aim.cpp) steers the game camera towards the head with these; the log shows FOV changes (aim zoom?).
std::atomic<float> g_gYaw{0}, g_gPitch{0}, g_gFovY{0};
std::atomic<uint64_t> g_gSerial{0};
void NoteGameCamera(const float* v, const float* p) {
    const float fx = v[2], fy = v[6], fz = v[10];  // view columns = camera axes in world; column 2 = forward (+z)
    const float yaw = atan2f(fx, fz) * 57.29578f, pitch = asinf(fy < -1 ? -1 : fy > 1 ? 1 : fy) * 57.29578f;
    const float fov = p[5] > 1e-4f ? 2.f * atanf(1.f / p[5]) * 57.29578f : 0.f;
    const float old = g_gFovY.exchange(fov);
    g_gYaw = yaw;
    g_gPitch = pitch;
    ++g_gSerial;
    {   // dev: cdvr_camlog.trigger "N" -> game camera every 100 ms for N seconds
        static ULONGLONG s_poll = 0, s_until = 0, s_next = 0;
        const ULONGLONG now = GetTickCount64();
        if (now - s_poll > 500) {
            s_poll = now;
            const std::wstring trig = vr::g_gameDir + L"\\cdvr_camlog.trigger";
            if (GetFileAttributesW(trig.c_str()) != INVALID_FILE_ATTRIBUTES) {
                int secs = 10;
                if (FILE* f = _wfopen(trig.c_str(), L"r")) { if (fscanf(f, "%d", &secs) != 1) secs = 10; fclose(f); }
                DeleteFileW(trig.c_str());
                s_until = now + (ULONGLONG)secs * 1000;
            }
        }
        if (now < s_until && now >= s_next) {
            s_next = now + 100;
            const float px = -(v[12] * v[0] + v[13] * v[1] + v[14] * v[2]), py = -(v[12] * v[4] + v[13] * v[5] + v[14] * v[6]),
                        pz = -(v[12] * v[8] + v[13] * v[9] + v[14] * v[10]);
            LOG("GAMECAM yaw %.2f pitch %.2f fov %.2f pos %.2f %.2f %.2f", yaw, pitch, fov, px, py, pz);
        }
    }
    static int s_logs = 0;
    if (old > 0 && fabsf(fov - old) > 0.02f * old && s_logs < 400) {
        ++s_logs;
        LOG("camhook: game camera FOV %.1f -> %.1f deg (yaw %.1f pitch %.1f)", old, fov, yaw, pitch);
    }
}

// ---- Head in the game camera (HeadInCamera)
// exe+0xD93210 (build 26776744) = CameraApply(controller, state, ...): builds the camera node transform from the
// controller's state (state+0x20 local position, +0x2C / +0x2E int16 sector, +0x30 orientation quaternion x y z w,
// +0x44 FOV) and writes it with SetCamTransform (exe+0x3C14420). The head pose is put into the state only for that
// call (restored after), so the camera NODE carries the head - aiming, crosshair ray, culling, compass and the render
// view all follow the head - while the controller's own yaw / pitch never sees it (no feedback).
using CamApply_t = void(__fastcall*)(void*, uint8_t*, uint8_t, uint8_t);
CamApply_t o_CamApply = nullptr;
std::atomic<bool> g_nodeInstalled{false};
std::atomic<int> g_nodeDev{-1};               // dev: -1 config, 0 off, 1 on
std::atomic<float> g_nodeTestYaw{0}, g_nodeTestPitch{0};
vrs::HeadSample g_nodeHead;                   // the head pose the node got (main thread)

// ---- Cutscene head at the source (user Nov 25) ----------------------------------
// The camera getter (exe+0x3C4B490, GetViewProj) blends a stack of camera objects: scene+0x1C0 = count, [scene+0x1B8]
// = array of entries, entry[0] = component pointer (camera object = component - 0x28), entry+8 = blend data. Each camera
// object keeps its local transform at +0x50 (0x2C bytes, the GetCamTransform layout: +0x0C quat xyzw, +0x1C pos, +0x28
// sector) - the FOV blend site (`vmulss xmm2,xmm1,xmm9; vaddss xmm3,xmm2,xmm3; vmovss [rbx+9Ch],xmm3`,
// exe+0x3C4BD15 in build 26776744) - a head written there (component + 0x34 = object + 0x5C).
// While the rendered camera is scripted, every stack camera that is not the gameplay node gets q = q * q_head and
// pos += q * head + q_new * eye (as CameraApply does for the node) before each getter call. Keep scheme: the game's own
// value is remembered and put back first whenever the object still holds what we wrote (no accumulation); a new value
// from the game replaces it. Objects that leave the stack are forgotten without writing (they may be freed).
bool NodeWanted();
std::atomic<int> g_srcDev{-1};
bool SrcWanted() { const int d = g_srcDev.load(); return d >= 0 ? d == 1 : vr::g_config.scriptedAtSource; }
struct SrcCam { uint8_t* obj = nullptr; uint8_t orig[0x2C]; uint8_t wr[0x2C]; bool seen = false; };
SrcCam g_srcCams[8];
vrs::HeadSample g_srcHead;   // head pose written this frame (ApplyHead records it as the used pose)
long long g_srcKey = -1;     // present * 2 + pass of g_srcHead
long g_srcN = 0, g_srcFresh = 0, g_srcKept = 0;
ULONGLONG g_srcLogAt = 0;
bool g_srcWas = false;

static void SourceHead(uint8_t* scene) {
    const bool want = SrcWanted() && NodeWanted() && !g_nodeRendered.load(std::memory_order_relaxed);
    int n = 0;
    uint8_t** arr = nullptr;
    if (scene) { n = *reinterpret_cast<int*>(scene + 0x1C0); arr = *reinterpret_cast<uint8_t***>(scene + 0x1B8); }
    if (n < 0 || n > 16 || !arr) n = 0;
    for (auto& c : g_srcCams) c.seen = false;
    int applied = 0;
    const int pass = stereo_render::SyncPass();
    if (want) {
        const long long key = (long long)vrs::PresentCount() * 2 + (pass < 0 ? 0 : pass);
        if (key != g_srcKey) { g_srcHead = vrs::LatestHead(); g_srcKey = key; }
    }
    const vrs::HeadSample& h = g_srcHead;
    for (int i = 0; i < n; ++i) {
        uint8_t* e = arr[i];
        if (!e) continue;
        uint8_t* comp = *reinterpret_cast<uint8_t**>(e);
        if (!comp) continue;
        uint8_t* obj = comp - 0x28;
        uint8_t* tr = obj + 0x50;
        SrcCam* sc = nullptr;
        for (auto& c : g_srcCams) if (c.obj == obj) { sc = &c; break; }
        if (sc) sc->seen = true;
        const bool ours = sc && memcmp(tr, sc->wr, 0x2C) == 0;
        if (!want || !h.valid) {  // off: give the game back its own value if it still holds ours
            if (ours) memcpy(tr, sc->orig, 0x2C);
            if (sc) sc->obj = nullptr;
            continue;
        }
        uint8_t base[0x2C];
        memcpy(base, ours ? sc->orig : tr, 0x2C);
        // the gameplay node (what CameraApply wrote) is left alone - it already carries the head
        float bp[3];
        int16_t bs[2];
        memcpy(bp, base + 0x1C, 12);
        memcpy(bs, base + 0x28, 4);
        const float dx = bp[0] - g_nodePos[0], dy = bp[1] - g_nodePos[1], dz = bp[2] - g_nodePos[2];
        if (bs[0] == g_nodeSec[0] && bs[1] == g_nodeSec[1] && dx * dx + dy * dy + dz * dz < 0.25f) {
            if (ours) memcpy(tr, sc->orig, 0x2C);
            if (sc) sc->obj = nullptr;
            continue;
        }
        if (!sc) {
            for (auto& c : g_srcCams) if (!c.obj) { sc = &c; break; }
            if (!sc) continue;
            sc->obj = obj;
            sc->seen = true;
        }
        if (ours) ++g_srcKept; else ++g_srcFresh;
        memcpy(sc->orig, base, 0x2C);
        float q[4], qh[4] = {-h.rel.q[0], -h.rel.q[1], h.rel.q[2], h.rel.q[3]}, qn[4];
        memcpy(q, base + 0x0C, 16);
        const float ty = g_nodeTestYaw.load(), tp = g_nodeTestPitch.load();
        if (ty != 0.f || tp != 0.f) {  // dev: the same fixed turn as the node test
            const float hy = ty * 0.5f * 0.01745329f, hp = tp * 0.5f * 0.01745329f;
            const float qy[4] = {0, sinf(hy), 0, cosf(hy)}, qp[4] = {-sinf(hp), 0, 0, cosf(hp)};
            vrs::QuatMul(qy, qp, qh);
        }
        vrs::QuatMul(q, qh, qn);
        float t[3] = {0, 0, 0}, w[3], pn[3];
        if (vr::g_config.positionTracking && ty == 0.f && tp == 0.f)
            for (int k = 0; k < 3; ++k) t[k] = (k == 2 ? -h.rel.p[k] : h.rel.p[k]) * vr::g_config.worldScale;
        vrs::QuatRotate(q, t, w);
        for (int k = 0; k < 3; ++k) pn[k] = bp[k] + w[k];
        if (pass == 0 || pass == 1) {
            float te[3], we[3];
            for (int k = 0; k < 3; ++k)
                te[k] = (k == 2 ? -h.eye[pass].p[k] : h.eye[pass].p[k]) * vr::g_config.ipdScale * vr::g_config.worldScale;
            vrs::QuatRotate(qn, te, we);
            for (int k = 0; k < 3; ++k) pn[k] += we[k];
        }
        memcpy(tr + 0x0C, qn, 16);
        memcpy(tr + 0x1C, pn, 12);
        memcpy(sc->wr, tr, 0x2C);
        ++applied;
        if (g_srcN++ == 0)
            LOG("camhook: cutscene head at the source: camera object %p (stack entry %d of %d, %.1f m from the game camera)",
                obj, i, n, sqrtf(dx * dx + dy * dy + dz * dz));
    }
    for (auto& c : g_srcCams) if (c.obj && !c.seen) c.obj = nullptr;  // left the stack: forget, never write
    if (scene && n > 0) {  // only calls that walked a stack decide the frame's state
        const bool on = applied > 0;
        g_srcActive.store(on, std::memory_order_relaxed);
        if (on != g_srcWas) {
            g_srcWas = on;
            LOG("camhook: cutscene head at the source %s", on ? "ON (the scripted camera carries head + eye)" : "off");
        }
    }
    if (g_srcN && GetTickCount64() - g_srcLogAt > 10000) {
        g_srcLogAt = GetTickCount64();
        LOG("camhook: cutscene head at the source: %ld writes (%ld new game values, %ld kept)", g_srcN, g_srcFresh, g_srcKept);
    }
}
bool g_nodeFresh = false;                     // set by CameraApply, consumed by the next main-view ApplyHead


bool NodeWanted() {
    const int d = g_nodeDev.load(std::memory_order_relaxed);
    const bool on = d >= 0 ? d == 1 : vr::g_config.headInCamera;
    // user 2026-11-23: with head aim off, the game camera (and so the bow) must not follow the head
    return on && vr::g_config.headAim && g_nodeInstalled.load(std::memory_order_relaxed) && vr::g_config.vrMode >= 1 &&
           vr::g_config.vrOutput;
}

// Keep variant: the head-turned camera STAYS in the controller's state until the
// next call, so everything that reads the state later in the frame (crosshair, arrow direction, aim IK) sees the
// head. When the game hands our own value back unchanged (|q . q_written| >= 0.999999 and the same position), it is
// swapped for the controller's original first - no feedback. CDVR 0.9 / 0.10 restored right after the call: the bow
// followed the head but the crosshair and the shots stayed on the body direction (user, 2026-11-23).
struct NodeKeep { float origQ[4], origP[3], wrQ[4], wrP[3]; bool have; };
NodeKeep g_keep{};
std::atomic<long> g_keepSwaps{0}, g_keepFresh{0};
bool IsOurs(const float* q, const float* p) {
    if (!g_keep.have) return false;
    const float d = q[0] * g_keep.wrQ[0] + q[1] * g_keep.wrQ[1] + q[2] * g_keep.wrQ[2] + q[3] * g_keep.wrQ[3];
    if (fabsf(d) < 0.999999f) return false;
    for (int i = 0; i < 3; ++i) if (fabsf(p[i] - g_keep.wrP[i]) > 1e-3f) return false;
    return true;
}

// CameraSync (user Nov 23: spinning the camera with the right stick, the character sometimes looks small - "like AER"):
// the camera controller keeps turning on the right-eye frame although its clock is held, so the two eyes were drawn
// from cameras up to several degrees / centimetres apart (extra or negative baseline). The right-eye frame now gets
// the left frame's camera state (+0x20..+0x48: position, sector, orientation, FOV) for the CameraApply call; the
// controller's own state is restored afterwards, so its motion shows up on the next left frame.
// CDVR 1.1 (version-agnostic): the controller state's offsets come from the matched code (vmovups xmm0,[rdi+Q] ...
// lea rdx,[rdi+P]): position P (sector P + 0x0C), orientation Q, FOV Q + 0x14. Build 26776744: P 0x20, Q 0x30.
size_t g_oPos = 0x20, g_oQ = 0x30;
constexpr size_t kCamLen = 0x28;
#define kCamOff g_oPos
std::atomic<bool> g_layoutBad{false};
std::atomic<float> g_ngYaw{0}, g_ngPitch{0};
std::atomic<ULONGLONG> g_ngAt{0};
// the drawn main view (reconstruction source)
std::atomic<float> g_mvTan[4];
std::atomic<float> g_mvNear{0};
std::atomic<ULONGLONG> g_mvAt{0};
std::atomic<long> g_layoutGood{0}, g_layoutBadN{0};
uint8_t g_leftCam[kCamLen];
ULONGLONG g_leftCamAt = 0;
std::atomic<long> g_syncHeld{0}, g_syncMissed{0};
double g_syncDiffDeg = 0, g_syncDiffMax = 0;
long g_syncDiffN = 0;
std::atomic<int> g_camSyncDev{-1};
// User Nov 24 (overhead shot, test 105 era): the ground (terrain, some boards) had ZERO disparity while rocks / plants
// beside it had ~10 px - the terrain is placed from the camera node's position, not from the render camera position
// we offset per eye, so it rode with each eye and looked infinitely far ("standing on glass, the ground 50 ft below").
// EyeInNode: the eye-in-head offset goes into the camera node too (per stereo pass); the render view then adds none.
std::atomic<int> g_eyeNodeDev{-1};
bool EyeNodeWanted() { const int d = g_eyeNodeDev.load(); return d >= 0 ? d == 1 : vr::g_config.eyeInNode; }
bool g_nodeEyeIn = false;  // this frame's node carries the eye offset (consumed with g_nodeFresh)
std::atomic<long> g_eyeNodeN{0};
bool CamSyncWanted() { const int d = g_camSyncDev.load(); return d >= 0 ? d == 1 : vr::g_config.cameraSync; }

void Hk_CamApplyInner(void* ctrl, uint8_t* state, uint8_t a, uint8_t b);
void __fastcall Hk_CamApply(void* ctrl, uint8_t* state, uint8_t a, uint8_t b) {
    g_nodeCalls.fetch_add(1, std::memory_order_relaxed);
    if (!state || g_layoutBad.load(std::memory_order_relaxed)) return o_CamApply(ctrl, state, a, b);
    {   // layout check: a unit quaternion and a finite position, else this call passes unmodified
        float q[4], p[3];
        memcpy(q, state + g_oQ, 16);
        memcpy(p, state + g_oPos, 12);
        const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
        const bool ok = n > 0.98f && n < 1.02f && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) &&
                        fabsf(p[0]) < 1e7f && fabsf(p[1]) < 1e7f && fabsf(p[2]) < 1e7f;
        if (ok) g_layoutGood.fetch_add(1, std::memory_order_relaxed);
        else if (g_layoutBadN.fetch_add(1, std::memory_order_relaxed) == 200 && g_layoutGood.load() < 20) {
            g_layoutBad = true;
            compat::LayoutProblem("camera apply (head in the game camera)");
        }
        if (!ok) return o_CamApply(ctrl, state, a, b);
    }
    // CameraSync belongs to synchronized stereo (the right frame repeats the left frame's moment); Fast Stereo
    // Reconstruction runs the clock every frame, so the camera moves on every frame
    const int pass = stereo_render::WarpActive() ? -1 : stereo_render::SyncPass();
    if (pass == 0) {
        memcpy(g_leftCam, state + kCamOff, kCamLen);
        g_leftCamAt = GetTickCount64();
    } else if (pass == 1 && g_leftCamAt && GetTickCount64() - g_leftCamAt < 200) {
        // how far the controller moved since the left frame (orientation angle), logged as a statistic
        float ql[4], qr[4];
        memcpy(ql, g_leftCam + (g_oQ - g_oPos), 16);
        memcpy(qr, state + g_oQ, 16);
        const double dot = std::fabs((double)ql[0] * qr[0] + (double)ql[1] * qr[1] + (double)ql[2] * qr[2] + (double)ql[3] * qr[3]);
        const double deg = 2.0 * std::acos(std::min(1.0, dot)) * 57.29578;
        g_syncDiffDeg += deg;
        g_syncDiffN++;
        if (deg > g_syncDiffMax) g_syncDiffMax = deg;
        if (g_syncDiffN >= 300) {
            LOG("CameraSync %s: game camera turned %.3f deg on average (max %.2f) between the left and right frame; %ld held, %ld missed",
                CamSyncWanted() ? "on" : "off", g_syncDiffDeg / g_syncDiffN, g_syncDiffMax, g_syncHeld.load(), g_syncMissed.load());
            g_syncDiffDeg = g_syncDiffMax = 0;
            g_syncDiffN = 0;
        }
        if (CamSyncWanted() && !vr::g_config.headInCameraKeep) {
            uint8_t real[kCamLen];
            memcpy(real, state + kCamOff, kCamLen);
            memcpy(state + kCamOff, g_leftCam, kCamLen);
            Hk_CamApplyInner(ctrl, state, a, b);
            memcpy(state + kCamOff, real, kCamLen);
            g_syncHeld.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    } else if (pass == 1) {
        g_syncMissed.fetch_add(1, std::memory_order_relaxed);
    }
    Hk_CamApplyInner(ctrl, state, a, b);
}

// ---- Culling FOV (user Nov 26: NPCs vanish at ~80 deg, at the edge of the headset view) --------------------------------
// CameraApply clamps state+0x44 (the controller's FOV) and gives it to the camera node (SetFov exe+0x3C0F5F0); the
// render view's projection is replaced by the headset's anyway, so a wider node FOV only reaches the game systems that
// read the node (character visibility?). For that call only, state+0x44 is raised to the wanted FOV and restored after.
std::atomic<float> g_cullFovDev{-1.f};
std::atomic<long> g_cullFovN{0};
float g_cullFovLast = -1.f;
void Hk_CamApplyCore(void* ctrl, uint8_t* state, uint8_t a, uint8_t b);
void Hk_CamApplyInner(void* ctrl, uint8_t* state, uint8_t a, uint8_t b) {
    float f44;
    memcpy(&f44, state + g_oQ + 0x14, 4);
    const float dev = g_cullFovDev.load(std::memory_order_relaxed);
    float want = dev >= 0.f ? dev : vr::g_config.cullingFov;   // degrees, vertical; 0 = the game's, < 0 = headset
    if (want < 0.f) {   // headset: the widest half-angle of both eyes (the node is square, as the render), + 10 deg
        const vrs::HeadSample hs = vrs::LatestHead();
        float t = hs.tanUp;
        if (hs.tanDown > t) t = hs.tanDown;
        if (hs.tanLeft > t) t = hs.tanLeft;
        if (hs.tanRight > t) t = hs.tanRight;
        want = hs.valid ? 2.f * atanf(t * vr::g_config.fovScale) * 57.29578f + 10.f : 0.f;
        if (want > 150.f) want = 150.f;
    }
    if (fabsf(f44 - g_cullFovLast) > 0.5f && g_cullFovN.load() < 40) {
        g_cullFovN.fetch_add(1);
        LOG("camhook: game camera FOV value (state +0x44) %.4f -> %.4f, culling FOV %.1f", g_cullFovLast, f44, want);
        g_cullFovLast = f44;
    }
    if (want > 0.f && f44 > 0.f) {
        const float w = f44 < 3.2f ? want * 0.01745329f : want;   // the value may be radians
        if (w > f44) {
            memcpy(state + g_oQ + 0x14, &w, 4);
            Hk_CamApplyCore(ctrl, state, a, b);
            memcpy(state + g_oQ + 0x14, &f44, 4);
            return;
        }
    }
    Hk_CamApplyCore(ctrl, state, a, b);
}

void Hk_CamApplyCore(void* ctrl, uint8_t* state, uint8_t a, uint8_t b) {
    float pos[3], q[4];
    memcpy(pos, state + g_oPos, 12);
    memcpy(q, state + g_oQ, 16);
    if (IsOurs(q, pos)) {  // our head-turned value came back: the controller's own camera is the saved original
        memcpy(q, g_keep.origQ, 16);
        memcpy(pos, g_keep.origP, 12);
        memcpy(state + g_oPos, pos, 12);
        memcpy(state + g_oQ, q, 16);
        g_keepSwaps.fetch_add(1, std::memory_order_relaxed);
    } else if (g_keep.have) {
        g_keepFresh.fetch_add(1, std::memory_order_relaxed);
    }
    // CDVR 1.1: camera offsets (third person / first-person eye) and the first-person bob filter, on the gameplay node
    float adj[3] = {0, 0, 0};
    if (vr::g_config.vrOutput && vr::g_config.vrMode >= 1) {
        int16_t sec[2];
        memcpy(sec, state + g_oPos + 0x0C, 4);
        fp::NodeAdjust(pos, q, sec, stereo_render::SyncPass(), adj);
    }
    const bool haveAdj = adj[0] != 0.f || adj[1] != 0.f || adj[2] != 0.f;
    const float pos0[3] = {pos[0], pos[1], pos[2]};
    if (haveAdj) for (int i = 0; i < 3; ++i) pos[i] += adj[i];
    const vrs::HeadSample h = vrs::LatestHead();
    float qGame[4];
    memcpy(qGame, q, 16);
    if (!NodeWanted() || !h.valid) {
        g_keep.have = false;
        if (!haveAdj) return o_CamApply(ctrl, state, a, b);
        memcpy(state + g_oPos, pos, 12);
        o_CamApply(ctrl, state, a, b);
        memcpy(state + g_oPos, pos0, 12);
        return;
    }
    // CDVR 1.1: the game's own camera (before the head) for head steering (aim.cpp) - left / mono pass only
    if (stereo_render::SyncPass() != 1) {
        const float z[3] = {0, 0, 1};
        float fw[3];
        vrs::QuatRotate(q, z, fw);
        g_ngYaw = atan2f(fw[0], fw[2]) * 57.29578f;
        g_ngPitch = asinf(fw[1] < -1 ? -1 : fw[1] > 1 ? 1 : fw[1]) * 57.29578f;
        g_ngAt = GetTickCount64();
    }
    // head steering turned the game camera: the node gets the reference (q * D) so the view stays on the head
    {
        const float z[3] = {0, 0, 1};
        float fw[3], ry = 0, rp = 0;
        vrs::QuatRotate(q, z, fw);
        const float gy = atan2f(fw[0], fw[2]) * 57.29578f, gp = asinf(fw[1] < -1 ? -1 : fw[1] > 1 ? 1 : fw[1]) * 57.29578f;
        if (aim::NodeReference(gy, gp, &ry, &rp)) {
            // q = Yaw(ry) * Pitch(rp): yaw about +y (right positive), pitch up = rotation about -x (aim.cpp's Cam)
            const float hy = ry * 0.5f * 0.01745329f, hp = rp * 0.5f * 0.01745329f;
            const float qy[4] = {0, sinf(hy), 0, cosf(hy)}, qp[4] = {-sinf(hp), 0, 0, cosf(hp)};
            vrs::QuatMul(qy, qp, q);
        }
    }
    // head rotation in the game camera's axes: S = diag(1, 1, -1) conjugation of the OpenXR quaternion
    float qh[4] = {-h.rel.q[0], -h.rel.q[1], h.rel.q[2], h.rel.q[3]};
    const float ty = g_nodeTestYaw.load(), tp = g_nodeTestPitch.load();
    if (ty != 0.f || tp != 0.f) {  // dev: a fixed camera-local turn instead of the head (sign / feedback check)
        const float hy = ty * 0.5f * 0.01745329f, hp = tp * 0.5f * 0.01745329f;
        const float qy[4] = {0, sinf(hy), 0, cosf(hy)}, qp[4] = {-sinf(hp), 0, 0, cosf(hp)};  // pitch up = -x
        vrs::QuatMul(qy, qp, qh);
    }
    float qn[4];
    vrs::QuatMul(q, qh, qn);
    float t[3] = {0, 0, 0}, w[3];
    if (vr::g_config.positionTracking && ty == 0.f && tp == 0.f)
        for (int i = 0; i < 3; ++i) t[i] = (i == 2 ? -h.rel.p[i] : h.rel.p[i]) * vr::g_config.worldScale;
    vrs::QuatRotate(q, t, w);
    float pn[3] = {pos[0] + w[0], pos[1] + w[1], pos[2] + w[2]};
    g_nodeEyeIn = false;
    if (const int pass = stereo_render::SyncPass(); (pass == 0 || pass == 1) && EyeNodeWanted() && ty == 0.f && tp == 0.f) {
        float te[3], we[3];  // eye-in-head offset (OpenXR view space) in the head-turned camera's axes
        for (int i = 0; i < 3; ++i)
            te[i] = (i == 2 ? -h.eye[pass].p[i] : h.eye[pass].p[i]) * vr::g_config.ipdScale * vr::g_config.worldScale;
        vrs::QuatRotate(qn, te, we);
        for (int i = 0; i < 3; ++i) pn[i] += we[i];
        g_nodeEyeIn = true;
        if (g_eyeNodeN.fetch_add(1) == 0)
            LOG("camhook: eye offset put into the camera node (eye %d: %.3f %.3f %.3f m)", pass, we[0], we[1], we[2]);
    }
    memcpy(state + g_oPos, pn, 12);
    memcpy(state + g_oQ, qn, 16);
    memcpy(g_nodePos, pn, 12);
    memcpy(g_nodeQ, qn, 16);
    memcpy(g_nodeSec, state + g_oPos + 0x0C, 4);
    o_CamApply(ctrl, state, a, b);
    if (vr::g_config.headInCameraKeep) {
        memcpy(g_keep.origQ, qGame, 16);
        memcpy(g_keep.origP, pos0, 12);
        memcpy(g_keep.wrQ, qn, 16);
        memcpy(g_keep.wrP, pn, 12);
        g_keep.have = true;
    } else {
        memcpy(state + g_oPos, pos0, 12);
        memcpy(state + g_oQ, qGame, 16);
        g_keep.have = false;
    }
    g_nodeHead = h;
    g_nodeFresh = true;
    g_nodeApplied.fetch_add(1, std::memory_order_relaxed);
}

void InstallCamApply() {
    // vmovups xmm0,[rdi+30h]; vmovups [rbp+x],xmm0; mov r14,[rbx+88h]; lea rcx,[rdi+10h]; lea rdx,[rdi+20h]; call
    auto hits = FindPatternAny({"C5 F8 10 47 30 C5 F8 11 45 ?? 4C 8B B3 88 00 00 00 48 8D 4F 10 48 8D 57 20 E8",
                                "C5 F8 10 47 30 C5 F8 11 45 ?? 4C 8B B3 ?? ?? ?? ?? 48 8D 4F 10 48 8D 57 20 E8",
                                "C5 F8 10 ?? 30 C5 F8 11 ?? ?? 4C 8B ?? ?? ?? ?? ?? 48 8D ?? 10 48 8D ?? 20 E8"}, "camera apply (head in the game camera)");
    const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    if (hits.size() == 1) {
        uint8_t m[26] = {};
        SIZE_T g0 = 0;
        if (ReadProcessMemory(GetCurrentProcess(), (void*)hits[0], m, sizeof(m), &g0) && m[0] == 0xC5 && m[21] == 0x48 && m[22] == 0x8D) {
            g_oQ = m[4];
            g_oPos = m[24];
            if (g_oQ != 0x30 || g_oPos != 0x20) LOG("camhook: camera state layout changed (position +0x%zX, orientation +0x%zX) - using the new offsets", g_oPos, g_oQ);
            if (g_oQ < g_oPos + 0x0C || g_oQ - g_oPos > 0x18) { compat::LayoutProblem("camera apply (head in the game camera)"); return; }
        }
    }
    if (hits.size() != 1) {
        LOG("camhook: camera apply NOT FOUND (%zu matches) - head stays render-only (HeadInCamera off)", hits.size());
        return;
    }
    // function start: the prologue within 0x200 bytes before the site
    static const uint8_t kPro[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x20};
    uint8_t buf[0x200];
    SIZE_T got = 0;
    uintptr_t fn = FunctionStart(hits[0]);
    if (!fn && ReadProcessMemory(GetCurrentProcess(), (void*)(hits[0] - 0x200), buf, sizeof(buf), &got))
        for (int i = 0x200 - (int)sizeof(kPro); i >= 0; --i)
            if (!memcmp(buf + i, kPro, sizeof(kPro)) && (i == 0 || buf[i - 1] == 0xCC)) { fn = hits[0] - 0x200 + i; break; }
    if (!fn) {
        LOG("camhook: camera apply prologue NOT FOUND - HeadInCamera off");
        return;
    }
    MH_STATUS a = MH_CreateHook((void*)fn, (void*)&Hk_CamApply, (void**)&o_CamApply);
    MH_STATUS b = a == MH_OK ? MH_EnableHook((void*)fn) : a;
    g_nodeInstalled = b == MH_OK;
    LOG("camhook: camera apply exe+0x%llX hooked (%d / %d): the head goes into the game camera (HeadInCamera %d)",
        (unsigned long long)(fn - base), (int)a, (int)b, (int)vr::g_config.headInCamera);
}

EyeCamera g_eyeCam[2];
SRWLOCK g_eyeCamLock = SRWLOCK_INIT;
unsigned long long g_eyeCamSerial = 0;
void ApplyHead(float* v, float* p, int eye) {
    // HeadInCamera: the camera node already carries this frame's head pose -> only the eye-in-head pose here
    const bool src = g_srcActive.load(std::memory_order_relaxed) && !g_nodeRendered.load(std::memory_order_relaxed);
    const bool node = (g_nodeFresh && NodeWanted() && g_nodeRendered.load(std::memory_order_relaxed)) || src;
    g_nodeFresh = false;
    const vrs::HeadSample h = src ? g_srcHead : node ? g_nodeHead : vrs::LatestHead();
    if (!h.valid) return;
    vrs::Pose rel = h.rel, abs = h.abs;
    if (eye >= 0) {  // eye pose = head pose * eye-in-head pose (xrLocateViews in VIEW space)
        vrs::PoseMul(h.rel, h.eye[eye], &rel);
        vrs::PoseMul(h.abs, h.eye[eye], &abs);
    }
    const bool eyeIn = g_nodeEyeIn || src;  // the scripted camera already has the eye offset too
    g_nodeEyeIn = false;
    if (node) {  // render = node (game camera * head) * eye-in-head
        rel = eye >= 0 ? h.eye[eye] : vrs::Pose{};
        for (int i = 0; i < 3; ++i) rel.p[i] = eyeIn ? 0.f : rel.p[i] * vr::g_config.ipdScale;  // EyeInNode: the node has it
    }
    float M[3][3];
    vrs::QuatToMat3(rel.q, M);
    const float sgn[3] = {1, 1, -1};
    float Mg[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) Mg[i][j] = sgn[i] * sgn[j] * M[i][j];
    float t[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const float head = vr::g_config.positionTracking ? h.rel.p[i] : 0.f;
        t[i] = node ? sgn[i] * rel.p[i] * vr::g_config.worldScale  // eye-in-head offset (the node has the head)
                    : sgn[i] * (head + (rel.p[i] - h.rel.p[i])) * vr::g_config.worldScale;  // eye offset always applied
    }
    if (!node) {   // head aim (aim.cpp): render camera = game camera * D * head (D undoes the turn head aim gave the game camera)
        float D[3][3];
        aim::RenderOffset(D);
        float T[3][3], tt[3];
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) T[i][j] = D[i][0] * Mg[0][j] + D[i][1] * Mg[1][j] + D[i][2] * Mg[2][j];
            tt[i] = D[i][0] * t[0] + D[i][1] * t[1] + D[i][2] * t[2];
        }
        memcpy(Mg, T, sizeof(T));
        memcpy(t, tt, sizeof(tt));
    }
    // The renderer places the camera from its world position (sector + local floats, camera-relative rendering), not
    // from the view's translation (test 018: eye offsets in the view had no effect). The head / eye offset in world
    // axes (w = tg * V3^T, original view) is added to that position by Hk_CamPos right after this call.
    for (int r = 0; r < 3; ++r) t_posOff[r] = tg0(t, v, r);
    t_posPending = true;
    t_posEye = eye;
    for (int row = 0; row < 4; ++row) {
        float* r = v + row * 4;
        const float a[3] = {r[0], r[1], r[2]};
        for (int j = 0; j < 3; ++j) r[j] = a[0] * Mg[0][j] + a[1] * Mg[1][j] + a[2] * Mg[2][j];
    }
    for (int j = 0; j < 3; ++j) v[12 + j] -= t[0] * Mg[0][j] + t[1] * Mg[1][j] + t[2] * Mg[2][j];
    // CDVR 1.1: reconstruction draws a little more than the headset shows (ReconCover) so both rebuilt eyes have picture
    // to their outer edges (each eye sits half an eye distance off the drawn centre)
    // CDVR 1.3.2: the eye-size view of GOTGVR 0.6.97 (recon_view.h) instead of the wide symmetric view + margin (too wide:
    // 4616 pixels instead of ~3930 at the headset's density)
    const float s = vr::g_config.fovScale;
    float tanV = (h.tanUp > h.tanDown ? h.tanUp : h.tanDown) * s;
    float tanH = (h.tanLeft > h.tanRight ? h.tanLeft : h.tanRight) * s;
    if (eye < 0 && stereo_render::ReconActive()) {
        float rhx = 0, rhy = 0;
        if (reconview::EyeSizeView(h.eyeTan, vr::g_config.reconEyeCover, &rhx, &rhy)) { tanH = rhx * s; tanV = rhy * s; }
    }
    if (eye >= 0) {
        tanV = (h.eyeTan[eye][0] > h.eyeTan[eye][1] ? h.eyeTan[eye][0] : h.eyeTan[eye][1]) * s;
        tanH = (h.eyeTan[eye][2] > h.eyeTan[eye][3] ? h.eyeTan[eye][2] : h.eyeTan[eye][3]) * s;
    }
    // CDVR 1.3.1: Native draws each eye with the headset's own (asymmetric) frustum - the eye's outer side is wider than
    // its nose side (Pimax Dream Air: 1.605 / 0.918). 1.3.0 drew a symmetric frustum as wide as the outer side on both
    // sides: about 27 % more width than the headset shows (4352 instead of 3420 pixels). Off-centre projection:
    // ndc x = x/z * 2/(L+R) + (L-R)/(L+R), ndc y = y/z * 2/(U+D) + (D-U)/(U+D).
    float aL = 0, aR = 0, aU = 0, aD = 0;
    const bool asym = eye >= 0 && vr::g_config.asymmetricEyes;
    if (asym) {
        aU = h.eyeTan[eye][0] * s; aD = h.eyeTan[eye][1] * s; aL = h.eyeTan[eye][2] * s; aR = h.eyeTan[eye][3] * s;
        if (aL + aR < 0.1f || aU + aD < 0.1f) aL = aR = aU = aD = 0;
    }
    if (eye >= 0 && stereo_render::WarpActive()) {
        // CDVR 1.4 Fast Stereo Reconstruction (Stereo Recon v2 "drawn view"): every drawn eye covers what BOTH eyes see,
        // so the eye rebuilt from it has picture out to its own outer edge (else that strip would only ever come from
        // its own frame of the tick before). Union of the two frusta, width grown 3 % around its centre for parallax.
        float L = 0, R = 0, U = 0, D = 0;
        FastUnionTangents(h.eyeTan, &L, &R, &U, &D);
        aL = L * s; aR = R * s; aU = U * s; aD = D * s;
    }
    if (!g_noProj.load(std::memory_order_relaxed)) {
        if (aL > 0.f) {
            p[0] = 2.f / (aL + aR);
            p[5] = 2.f / (aU + aD);
            p[8] += (aL - aR) / (aL + aR);
            p[9] += (aD - aU) / (aU + aD);
        } else {
            p[0] = 1.f / tanH;
            p[5] = 1.f / tanV;
        }
    }
    if (eye < 0) {   // CDVR 1.1: the drawn centre view (reconstruction rebuilds both eyes from it)
        const float tx = p[0] > 1e-4f ? 1.f / p[0] : tanH, ty = p[5] > 1e-4f ? 1.f / p[5] : tanV;
        g_mvTan[0] = -tx; g_mvTan[1] = tx; g_mvTan[2] = ty; g_mvTan[3] = -ty;
        const float nz = p[14] > 1e-4f && p[14] < 50.f ? p[14] : p[11] > 1e-4f && p[11] < 50.f ? p[11] : 0.f;  // reversed-Z infinite: near
        g_mvNear = nz;
        g_mvAt = GetTickCount64();
    }
    // CDVR dev (jitter research): extra projection offset on the right eye, NDC units (config JitterTestNdc x / y)
    if (eye == 1) { p[8] += vr::g_config.jitterTestNdc[0]; p[9] += vr::g_config.jitterTestNdc[1]; }
    {  // JitterSync: same jitter for both eyes of a tick, one Halton phase per tick
        float jx = 0, jy = 0;
        if (jittersync::ProjOffset(eye, &jx, &jy)) { p[8] += jx; p[9] += jy; }
    }
    if (eye >= 0) {   // CDVR 1.4: the camera this eye is drawn with (frame warp / Fast Stereo Reconstruction)
        EyeCamera ec{};
        float ax[3][3];
        for (int c = 0; c < 3; ++c)
            for (int j = 0; j < 3; ++j) ax[c][j] = v[j * 4 + c];   // column c of the 3x3 = camera axis c in world
        for (int j = 0; j < 3; ++j) {
            ec.right[j] = ax[0][j];
            ec.up[j] = ax[1][j];
            ec.back[j] = -ax[2][j];   // the game's camera looks down +column 2 (clip w = view z)
            ec.pos[j] = -(v[12] * ax[0][j] + v[13] * ax[1][j] + v[14] * ax[2][j]);
        }
        if (aL > 0.f) { ec.tan[0] = -aL; ec.tan[1] = aR; ec.tan[2] = aU; ec.tan[3] = -aD; }
        else { ec.tan[0] = -tanH; ec.tan[1] = tanH; ec.tan[2] = tanV; ec.tan[3] = -tanV; }
        ec.nearZ = p[14] > 1e-4f && p[14] < 50.f ? p[14] : p[11] > 1e-4f && p[11] < 50.f ? p[11] : 0.f;
        ec.valid = ec.nearZ > 0.f;
        AcquireSRWLockExclusive(&g_eyeCamLock);
        ec.serial = ++g_eyeCamSerial;
        g_eyeCam[eye] = ec;
        const EyeCamera other = g_eyeCam[eye ^ 1];
        ReleaseSRWLockExclusive(&g_eyeCamLock);
        static ULONGLONG s_log = 0;
        if (other.valid && GetTickCount64() - s_log > 30000) {
            s_log = GetTickCount64();
            float d[3] = {ec.pos[0] - other.pos[0], ec.pos[1] - other.pos[1], ec.pos[2] - other.pos[2]};
            LOG("camhook: eye %d camera: pos %.2f %.2f %.2f, tan %.3f %.3f %.3f %.3f, near %.3f; eye %d - eye %d along right %.4f up "
                "%.4f back %.4f",
                eye, ec.pos[0], ec.pos[1], ec.pos[2], ec.tan[0], ec.tan[1], ec.tan[2], ec.tan[3], ec.nearZ, eye, eye ^ 1,
                d[0] * ec.right[0] + d[1] * ec.right[1] + d[2] * ec.right[2], d[0] * ec.up[0] + d[1] * ec.up[1] + d[2] * ec.up[2],
                d[0] * ec.back[0] + d[1] * ec.back[1] + d[2] * ec.back[2]);
        }
    }
    vrs::UsedSample u;
    u.valid = true;
    u.abs = abs;
    u.eye = eye;
    u.tanHalfV = tanV;
    u.tanHalfH = tanH;
    if (aL > 0.f) u.tanL = aL, u.tanR = aR, u.tanU = aU, u.tanD = aD;
    u.presentTag = vrs::PresentCount();
    vrs::RecordUsed(u);
    const long n = g_hmdApplied.fetch_add(1);
    if (n == 0 || (eye >= 0 && !g_loggedStereo.exchange(true)))
        LOG("camhook: head tracking active on the main view (%s, FOV %.1f x %.1f deg, position %s, world scale %.2f)",
            eye >= 0 ? "alternate eyes" : "mono", 2 * atanf(tanH) * 57.29578f, 2 * atanf(tanV) * 57.29578f,
            vr::g_config.positionTracking ? "on" : "off", vr::g_config.worldScale);
}

void* __fastcall Hk_GetViewProj(void* self, float* view, float* proj, void* cam) {
    SourceHead(static_cast<uint8_t*>(self));  // cutscene head at the source (before the getter blends the stack)
    void* r = o_GetViewProj(self, view, proj, cam);
    g_calls.fetch_add(1, std::memory_order_relaxed);
    const bool main = g_mainRet && (uintptr_t)_ReturnAddress() == g_mainRet;
    if (g_sitesOn.load(std::memory_order_relaxed) && view && proj) {
        AcquireSRWLockExclusive(&g_siteLock);
        const uintptr_t ra = (uintptr_t)_ReturnAddress();
        int i = 0;
        while (i < g_nSites && g_sites[i].ret != ra) ++i;
        if (i == g_nSites && g_nSites < 32) {
            SiteRec& r = g_sites[g_nSites++];
            r = SiteRec{ra, 0};
            for (int k = 0; k < 3; ++k) {
                r.fwd[k] = view[k * 4 + 2];
                r.pos[k] = -(view[12] * view[k * 4] + view[13] * view[k * 4 + 1] + view[14] * view[k * 4 + 2]);
            }
            r.sx = proj[0];
            r.sy = proj[5];
        }
        if (i < 32) ++g_sites[i].n;
        ReleaseSRWLockExclusive(&g_siteLock);
    }
    if (main) g_mainCalls.fetch_add(1, std::memory_order_relaxed);
    if (g_flashSite && (uintptr_t)_ReturnAddress() == g_flashSite && view && g_flashReq.load(std::memory_order_relaxed) > 0) {
        const float R[16] = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1};
        Mul(view, R, view);
        if (g_flashReq.fetch_sub(1) == g_flashN) {
            g_flashPresent = (long long)vrs::PresentCount();
            LOG("camhook: FLASH (180 deg, %d calls) on site exe+0x%llX at present %lld", g_flashN,
                (unsigned long long)(g_flashSite - (uintptr_t)GetModuleHandleW(nullptr)), g_flashPresent.load());
        }
    }
    if (main) {
        const int eye = stereo_render::NextEye();
        if (view && proj) {
            NoteGameCamera(view, proj);
            aim::OnGameCamera(g_gYaw.load(), g_gPitch.load(), g_gFovY.load());
        }
        if (view && proj && vr::g_config.vrMode >= 1 && vr::g_config.vrOutput) ApplyHead(view, proj, eye);
        LogScriptFixSites();
        static long s_stackLogs = 0;
        if (g_mainCalls.load(std::memory_order_relaxed) % 1500 == 0 && s_stackLogs < 3) {
            ++s_stackLogs;
            stackdump::Log("main view");
        }
        if (!g_flashSite && view && g_flashReq.load(std::memory_order_relaxed) > 0) {
            const float R[16] = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1};
            Mul(view, R, view);
            if (g_flashReq.fetch_sub(1) == g_flashN) {
                g_flashPresent = (long long)vrs::PresentCount();
                LOG("camhook: FLASH (180 deg, %d updates) from main update %ld at present %lld, eye %d", g_flashN, g_mainCalls.load(),
                    g_flashPresent.load(), eye);
            }
        }
    }
    if (!main && view && g_nCull.load(std::memory_order_relaxed)) {  // dev (culling hunt): the test yaw on chosen other calls
        const uintptr_t ra = (uintptr_t)_ReturnAddress();
        const int nc = g_nCull.load(std::memory_order_relaxed);
        for (int i = 0; i < nc; ++i)
            if (g_cullSites[i] == ra) {
                const float yaw = g_yawDeg.load(std::memory_order_relaxed);
                if (yaw != 0.f) {
                    const float a = yaw * 0.01745329f, c = cosf(a), s = sinf(a);
                    const float R[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
                    Mul(view, R, view);
                }
                break;
            }
    }
    if (main && view && proj) {
        const float yaw = g_yawDeg.load(std::memory_order_relaxed);
        if (yaw != 0.f) {
            // turn the camera about its own up axis: v_cam' = v_cam * R (row vectors)
            const float a = yaw * 0.01745329f, c = cosf(a), s = sinf(a);
            const float R[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
            Mul(view, R, view);
        }
        memcpy(g_lastView, view, 64);
        memcpy(g_lastProj, proj, 64);
        g_haveLast = true;
    }
    return r;
}

DWORD WINAPI Thread(LPVOID) {
    // signatures (build 26776744): the getter's prologue (frame size, +0x1C0 view count kept, rel32 wildcarded),
    // then its call site in the per-frame function (lea r8,[rbp-0x40]; lea rdx,[rbp-0x80]; call rel32)
    const char* kFn = "48 8B C4 4C 89 40 18 48 89 50 10 48 89 48 08 55 53 57 41 56 48 8D A8 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? "
                      "4C 8B F2 49 8B D9 8B 91 C0 01 00 00 49 8B F8 89 54 24 ?? 85 D2 0F 84";   // frame sizes wildcarded (Nov 26 update changed them)
    const char* kSite = "4C 8D 45 C0 48 8D 55 80 E8 ?? ?? ?? ?? 48 8B 46 60 48 8B 90 A0 02 00 00";
    for (int attempt = 0; attempt < 60 && !g_target; ++attempt) {
        Sleep(attempt ? 1000 : 3000);
        auto fn = FindAll(kFn);
        if (fn.size() != 1) fn = FindAll("48 8B C4 4C 89 40 18 48 89 50 10 48 89 48 08 55 53 57 41 56 48 8D A8 ?? ?? ?? ?? 48 81 EC ?? ?? ?? ?? "
                                         "4C 8B F2 49 8B D9 8B 91 ?? ?? 00 00 49 8B F8 89 54 24 ?? 85 D2 0F 84");  // view-count offset wildcarded
        if (fn.size() == 1) {
            compat::Note("view getter", true, 0);
            g_target = fn[0];
            LOG("camhook: view getter found by prologue signature at exe+0x%llX", (unsigned long long)(g_target - (uintptr_t)GetModuleHandleW(nullptr)));
            break;
        }
        auto site = FindAll(kSite);
        if (site.size() == 1) {
            int32_t rel = 0;
            SIZE_T got = 0;
            if (ReadProcessMemory(GetCurrentProcess(), (void*)(site[0] + 9), &rel, 4, &got)) {
                g_target = site[0] + 13 + rel;
                LOG("camhook: view getter found through its call site exe+0x%llX -> exe+0x%llX",
                    (unsigned long long)(site[0] - (uintptr_t)GetModuleHandleW(nullptr)),
                    (unsigned long long)(g_target - (uintptr_t)GetModuleHandleW(nullptr)));
                break;
            }
        }
        if (attempt == 0) LOG("camhook: signatures not found yet (prologue %zu matches, call site %zu) - retrying", fn.size(), site.size());
    }
    if (!g_target) { compat::Note("view getter", false, 0); LOG("camhook: view getter NOT FOUND - unsupported game version, head tracking off"); return 0; }
    {
        // The view the scene renders with: SceneView::updateCamera (exe+0x3C4B220 in build 26776744) calls the getter
        // with its own two identity matrices and hands them to the scene (vtable +0x270). Found in test 017 by
        // flashing each caller: only this one turns the picture. (The per-frame call at kSite feeds other systems.)
        const char* kRender = "C5 F8 11 4D C0 C5 F8 11 45 D0 E8 ?? ?? ?? ?? 40 38 3D ?? ?? ?? ?? 74 24";
        auto site = FindPatternAny({kRender, "C5 F8 11 4D ?? C5 F8 11 45 ?? E8 ?? ?? ?? ?? 40 38 3D ?? ?? ?? ?? 74 ??"}, "render view call");
        int32_t rel = 0;
        SIZE_T got = 0;
        const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
        if (site.size() == 1 && ReadProcessMemory(GetCurrentProcess(), (void*)(site[0] + 11), &rel, 4, &got) &&
            site[0] + 15 + rel == g_target) {
            g_mainRet = site[0] + 15;
            LOG("camhook: render view call site exe+0x%llX (only this view follows the head)", (unsigned long long)(g_mainRet - base));
        } else {
            LOG("camhook: render view call site NOT FOUND (%zu matches) - head tracking off", site.size());
        }
        // camera position call in the same function: lea rdx,[rsp+70h] ... call CamPos ; mov eax,[rbp-6Ch]
        auto ps = FindPatternAny({"48 8D 54 24 70 48 85 C0 48 8D 48 D8 48 0F 44 CF E8 ?? ?? ?? ?? 8B 45 94",
                                  "48 8D 54 24 ?? 48 85 C0 48 8D 48 ?? 48 0F 44 CF E8 ?? ?? ?? ?? 8B 45 ??"}, "camera position call");
        int32_t prel = 0;
        if (ps.size() == 1 && ReadProcessMemory(GetCurrentProcess(), (void*)(ps[0] + 17), &prel, 4, &got)) {
            g_posRet = ps[0] + 21;
            void* fn = (void*)(g_posRet + prel);
            MH_STATUS a = MH_CreateHook(fn, (void*)&Hk_CamPos, (void**)&o_CamPos);
            MH_STATUS b = a == MH_OK ? MH_EnableHook(fn) : a;
            LOG("camhook: camera position call exe+0x%llX -> exe+0x%llX, hook %d / %d", (unsigned long long)(ps[0] + 16 - base),
                (unsigned long long)((uintptr_t)fn - base), (int)a, (int)b);
        } else {
            LOG("camhook: camera position call NOT FOUND (%zu matches) - no stereo separation / head position", ps.size());
        }
        InstallCamApply();
        jitprobe::Install();
        render_features::Install();
        auto old = FindAll(kSite);
        if (old.size() == 1) LOG("camhook: (per-frame view call at exe+0x%llX - not modified)", (unsigned long long)(old[0] - base));
    }
    MH_STATUS s1 = MH_CreateHook((void*)g_target, (void*)&Hk_GetViewProj, (void**)&o_GetViewProj);
    MH_STATUS s2 = s1 == MH_OK ? MH_EnableHook((void*)g_target) : s1;
    LOG("camhook: hook on the view getter: create %d enable %d", (int)s1, (int)s2);
    if (s2 != MH_OK) return 0;
    const std::wstring trig = vr::g_gameDir + L"\\cdvr_camyaw.trigger";
    long lastCalls = 0;
    DWORD lastLog = GetTickCount();
    for (;;) {
        Sleep(200);
        if (GetFileAttributesW(trig.c_str()) != INVALID_FILE_ATTRIBUTES) {
            float v = 0;
            if (FILE* f = _wfopen(trig.c_str(), L"r")) { if (fscanf_s(f, "%f", &v) != 1) v = 0; fclose(f); }
            DeleteFileW(trig.c_str());
            g_yawDeg = v;
            LOG("camhook: test yaw %.1f deg", v);
        }
        static const std::wstring ftrig = vr::g_gameDir + L"\\cdvr_flash.trigger";
        if (GetFileAttributesW(ftrig.c_str()) != INVALID_FILE_ATTRIBUTES) {
            int n = 1, st = 1;
            unsigned long long site = 0;
            if (FILE* f = _wfopen(ftrig.c_str(), L"r")) { if (fscanf_s(f, "%d %d %llx", &n, &st, &site) < 1) n = 1; fclose(f); }
            g_flashSite = site ? (uintptr_t)GetModuleHandleW(nullptr) + (uintptr_t)site : 0;
            g_flashStride = st < 1 ? 1 : st > 16 ? 16 : st;
            DeleteFileW(ftrig.c_str());
            g_flashN = n < 1 ? 1 : n > 600 ? 600 : n;
            g_flashPresent = -1;
            g_flashReq = g_flashN;
        }
        static const std::wstring ctrig = vr::g_gameDir + L"\\cdvr_cullsite.trigger";
        if (GetFileAttributesW(ctrig.c_str()) != INVALID_FILE_ATTRIBUTES) {
            int n = 0;
            if (FILE* f = _wfopen(ctrig.c_str(), L"r")) {
                unsigned long long off;
                g_nCull = 0;
                while (n < 8 && fscanf_s(f, "%llx", &off) == 1)
                    if (off) g_cullSites[n++] = (uintptr_t)GetModuleHandleW(nullptr) + (uintptr_t)off;
                fclose(f);
            }
            DeleteFileW(ctrig.c_str());
            g_nCull = n;
            LOG("camhook: dev: test yaw also on %d other call site(s)", n);
        }
        static const std::wstring ntrig = vr::g_gameDir + L"\\cdvr_noproj.trigger";
        if (GetFileAttributesW(ntrig.c_str()) != INVALID_FILE_ATTRIBUTES) {
            int v = 1;
            if (FILE* f = _wfopen(ntrig.c_str(), L"r")) { if (fscanf_s(f, "%d", &v) != 1) v = 1; fclose(f); }
            DeleteFileW(ntrig.c_str());
            g_noProj = v != 0;
            LOG("camhook: dev: projection %s", v ? "left as the game made it" : "set to the headset FOV");
        }
        static const std::wstring strig = vr::g_gameDir + L"\\cdvr_camsites.trigger";
        if (GetFileAttributesW(strig.c_str()) != INVALID_FILE_ATTRIBUTES) {
            DeleteFileW(strig.c_str());
            AcquireSRWLockExclusive(&g_siteLock);
            g_nSites = 0;
            ReleaseSRWLockExclusive(&g_siteLock);
            const long m0 = g_mainCalls.load();
            g_sitesOn = true;
            Sleep(2000);
            g_sitesOn = false;
            const long m1 = g_mainCalls.load();
            AcquireSRWLockExclusive(&g_siteLock);
            const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
            LOG("camhook: call sites over 2 s (%ld main updates):", m1 - m0);
            for (int i = 0; i < g_nSites; ++i) {
                const SiteRec& r = g_sites[i];
                LOG("camhook:   exe+0x%llX %ld calls (%.2f per main) fwd (%.3f %.3f %.3f) pos (%.2f %.2f %.2f) sx %.3f sy %.3f%s",
                    (unsigned long long)(r.ret - base), r.n, m1 > m0 ? (double)r.n / (m1 - m0) : 0.0, r.fwd[0], r.fwd[1], r.fwd[2],
                    r.pos[0], r.pos[1], r.pos[2], r.sx, r.sy, r.ret == g_mainRet ? "  <- main" : "");
            }
            ReleaseSRWLockExclusive(&g_siteLock);
        }
        if (GetTickCount() - lastLog >= 5000) {
            const long c = g_calls.load();
            if (g_haveLast) {
                const float* v = g_lastView;
                float pos[3];
                for (int k = 0; k < 3; ++k) pos[k] = -(v[12] * v[k * 4] + v[13] * v[k * 4 + 1] + v[14] * v[k * 4 + 2]);
                LOG("camhook: %.1f calls/s (main %ld), yaw %.1f, view fwd (%.3f %.3f %.3f) pos (%.2f %.2f %.2f), proj sx %.4f sy %.4f near %.3f",
                    (c - lastCalls) * 1000.0 / (GetTickCount() - lastLog), g_mainCalls.load(), g_yawDeg.load(), v[2], v[6], v[10], pos[0], pos[1],
                    pos[2], g_lastProj[0], g_lastProj[5], g_lastProj[14]);
            } else {
                LOG("camhook: %ld calls so far", c);
            }
            lastCalls = c;
            lastLog = GetTickCount();
        }
    }
}

}  // namespace

float GameFovY() { return g_gFovY.load(std::memory_order_relaxed); }
bool NodeGameCamera(float* yawDeg, float* pitchDeg) {
    if (GetTickCount64() - g_ngAt.load() > 500) return false;
    *yawDeg = g_ngYaw.load();
    *pitchDeg = g_ngPitch.load();
    return true;
}
bool LastEyeCamera(int eye, EyeCamera* out) {
    if (eye < 0 || eye > 1) return false;
    AcquireSRWLockShared(&g_eyeCamLock);
    *out = g_eyeCam[eye];
    ReleaseSRWLockShared(&g_eyeCamLock);
    return out->valid;
}
bool MainViewCamera(float tan[4], float* nearZ) {
    if (GetTickCount64() - g_mvAt.load() > 1000 || g_mvNear.load() <= 0.f) return false;
    for (int i = 0; i < 4; ++i) tan[i] = g_mvTan[i].load();
    *nearZ = g_mvNear.load();
    return true;
}
bool HeadInCameraActive() { return NodeWanted() && g_nodeApplied.load() > 0; }
bool ScriptedCamera() { return NodeWanted() && g_nodeApplied.load() > 0 && !g_nodeRendered.load(); }
void ScriptFixDev(int on) { g_scriptFixDev = on; LOG("ScriptedEyeFix: dev %d", on); }
void CullFovDev(float deg) { g_cullFovDev = deg; LOG("camhook: dev: culling FOV %.1f (-1 = config)", deg); }
void DetectLimits(float d, float a) { g_detMaxDist = d; g_detMaxAngle = a; LOG("camhook: dev: game-camera check limits %.2f m, %.1f deg", d, a); }
void SourceHeadDev(int on) { g_srcDev = on; LOG("camhook: dev: cutscene head at the source %d", on); }
void LogScriptFixSites() {
    static ULONGLONG s_next = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < s_next || !g_extraTotal.load()) return;
    s_next = now + 10000;
    char buf[640]; int o = 0;
    const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    AcquireSRWLockShared(&g_extraLock);
    for (int k = 0; k < 16 && g_extra[k].ret; ++k)
        o += snprintf(buf + o, sizeof(buf) - o > 0 ? sizeof(buf) - o : 0, " exe+0x%llX x%ld%s", (unsigned long long)(g_extra[k].ret - base),
                      g_extra[k].n, g_extra[k].mainThread ? "" : "(other thread)");
    ReleaseSRWLockShared(&g_extraLock);
    LOG("camhook: scripted camera - eye offset also on %ld other reads of its position:%s", g_extraTotal.load(), o ? buf : "");
}
void EyeNodeDev(int on) { g_eyeNodeDev = on; LOG("EyeInNode: dev %d", on); }
void CamSyncDev(int on) { g_camSyncDev = on; LOG("CameraSync: dev %d", on); }

void NodeDev(int mode, float testYaw, float testPitch) {
    if (mode >= -1) g_nodeDev = mode;
    g_nodeTestYaw = testYaw;
    g_nodeTestPitch = testPitch;
    LOG("camhook: dev: HeadInCamera %d keep %d, test turn yaw %.1f pitch %.1f (camera apply calls %ld, applied %ld, own value back %ld, fresh %ld)",
        g_nodeDev.load(), (int)vr::g_config.headInCameraKeep, testYaw, testPitch, g_nodeCalls.load(), g_nodeApplied.load(),
        g_keepSwaps.load(), g_keepFresh.load());
}

bool GameCamera(float* yawDeg, float* pitchDeg, float* fovYDeg, uint64_t* serial) {
    if (!g_gSerial.load()) return false;
    *yawDeg = g_gYaw.load();
    *pitchDeg = g_gPitch.load();
    if (fovYDeg) *fovYDeg = g_gFovY.load();
    if (serial) *serial = g_gSerial.load();
    return true;
}

std::vector<uintptr_t> FindPattern(const char* pattern) { return FindAll(pattern); }
// CDVR 1.1 (version-agnostic): the exact signature first, then looser variants (struct offsets, stack-frame sizes and
// branch distances wildcarded - what game updates usually change). A variant counts only when it matches exactly once.
std::vector<uintptr_t> FindPatternAny(std::initializer_list<const char*> patterns, const char* what) {
    int i = 0;
    size_t first = 0;
    for (const char* p : patterns) {
        auto h = FindAll(p);
        if (i == 0) first = h.size();
        if (h.size() == 1) {
            if (i > 0 && what) LOG("compat: %s found by fallback signature %d (exact one: %zu matches) - game update handled", what, i, first);
            compat::Note(what, true, i);
            return h;
        }
        ++i;
    }
    compat::Note(what, false, 0);
    return {};
}
uintptr_t FuncStart(uintptr_t addr) { return FunctionStart(addr); }
long long FlashPresent() { return g_flashPresent.load(); }
int FlashStride() { return g_flashStride; }

void Install() {
    HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}  // namespace camhook
