// CDVR 1.1: frame limiter at the game's Present (FpsLimit, VR panel). Off by default: in VR the headset's frame wait
// already paces the game. Useful to hold an even lower rate than the GPU can keep (steady instead of jittering between
// two rates, cooler and quieter GPU), and in the flat screen mode. Counts game frames: in Native stereo two game frames
// make one VR frame. High-resolution waitable timer for the bulk of the wait, a short spin for the last 0.5 ms.
#include "framelimit.h"

#include <windows.h>

#include "config.h"
#include "log.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace framelimit {
namespace {
LARGE_INTEGER g_freq{}, g_next{};
HANDLE g_timer = nullptr;
int g_lastFps = -1;
long long g_waitedUs = 0, g_frames = 0;
}  // namespace

void BeforePresent() {
    const int fps = vr::g_config.fpsLimit;
    if (fps != g_lastFps) {
        g_lastFps = fps;
        g_next.QuadPart = 0;
        LOG("Frame limiter: %s", fps > 0 ? "on" : "off");
        if (fps > 0) LOG("Frame limiter: %d game frames per second", fps);
    }
    if (fps <= 0) return;
    if (!g_freq.QuadPart) QueryPerformanceFrequency(&g_freq);
    if (!g_timer) {
        g_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!g_timer) g_timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    }
    const long long period = g_freq.QuadPart / fps;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_next.QuadPart || now.QuadPart - g_next.QuadPart > period * 4) g_next.QuadPart = now.QuadPart;   // start / fell far behind
    const long long target = g_next.QuadPart;
    long long remain = target - now.QuadPart;
    const long long t0 = now.QuadPart;
    if (remain > 0) {
        const long long spin = g_freq.QuadPart / 2000;   // 0.5 ms
        if (remain > spin && g_timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(long long)((remain - spin) * 10000000LL / g_freq.QuadPart);   // relative, 100 ns
            if (SetWaitableTimer(g_timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(g_timer, 100);
        }
        do { YieldProcessor(); QueryPerformanceCounter(&now); } while (now.QuadPart < target);
    }
    g_waitedUs += (now.QuadPart - t0) * 1000000LL / g_freq.QuadPart;
    g_next.QuadPart = target + period;
    if (++g_frames % 3000 == 0) {
        LOG("Frame limiter: %d fps cap, waited %.2f ms per frame on average", fps, g_waitedUs / 3000.0 / 1000.0);
        g_waitedUs = 0;
    }
}

}  // namespace framelimit
