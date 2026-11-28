// CDVR (Crimson Desert VR) - dxgi.dll proxy entry point.
// CrimsonDesert.exe statically imports DXGI.dll (CreateDXGIFactory1 / 2), so this DLL next to the exe is loaded at
// start-up. Every dxgi export is forwarded to System32\dxgi.dll (proxy_dxgi.cpp). Real work runs on a thread.
//
// Stage 1 (2026-11-21): log + config + swap chain hooks + in-process OpenXR flat screen + vrkit menu. The FF16VR
// game hooks this source was forked from (camera, stereo, patches, Streamline, FSR ...) are NOT installed: they need
// Crimson Desert's own signatures first.

#include <windows.h>
#include <string>

#include "version.h"
#include "rawinput_hook.h"
#include "depthgrab.h"
#include "fp_presets.h"
#include "config.h"
#include "dxgi_hooks.h"
#include "log.h"
#include "rdoc.h"
#include "exit_trace.h"
#include "MinHook.h"
#include "dev_pad.h"
#include "gameinfo.h"
#include "camscan.h"
#include "camhook.h"
#include "letterbox.h"
#include "aim.h"
#include "fovdlss.h"
#include "sl_hooks.h"
#include "stereo_render.h"
#include "qpcprobe.h"

extern "C" void* g_dxgiProcs[];
extern "C" const char* const g_dxgiNames[];
extern "C" const int g_dxgiCount;

static HMODULE g_self = nullptr;
static HMODULE g_sysDxgi = nullptr;
static int g_dxgiMissing = 0;

static void FailStub() {}  // exports the system dxgi does not have (never called by the game)

static void ResolveDxgi() {
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\dxgi.dll");
    g_sysDxgi = LoadLibraryW(path);
    for (int i = 0; i < g_dxgiCount; ++i) {
        void* p = g_sysDxgi ? (void*)GetProcAddress(g_sysDxgi, g_dxgiNames[i]) : nullptr;
        if (!p) { p = (void*)&FailStub; ++g_dxgiMissing; }
        g_dxgiProcs[i] = p;
    }
}

static DWORD WINAPI InitThread(LPVOID) {
    using namespace vr;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_gameDir = exe;
    g_gameDir = g_gameDir.substr(0, g_gameDir.find_last_of(L"\\/"));

    LogInit((g_gameDir + L"\\cdvr.log").c_str());
    LOG("CDVR %s loaded as dxgi.dll proxy (build %s %s). Game: %ls", CDVR_VERSION, __DATE__, __TIME__, exe);
    LOG("System dxgi.dll %p, %d of %d exports not present there", g_sysDxgi, g_dxgiMissing, g_dxgiCount);
    gameinfo::LogExe();

    LoadConfig();
    sl_hooks::InstallIat();  // Streamline imports (per-eye DLSS viewports), before the game calls slInit
    exittrace::Install();
    if (!g_config.enabled) {
        LOG("Disabled in cdvr_config.txt");
        return 0;
    }
    const MH_STATUS mh = MH_Initialize();
    LOG("MinHook init: %d", (int)mh);
    fovdlss::Install();  // CDVR: foveated DLSS (NGX hooks; does nothing while FoveatedDlss = 0)
    ApplyFoveatedDlss();  // user Nov 25: the config's FoveatedDlss was only applied by the menu (first load ran without it)
    dev_pad::Install();  // XInput import hook (menu blocks the game's pad) + test pad trigger
    rawinput::Install(); // CDVR 1.1: Raw Input import hook (the VR panel's mouse, first-person zoom)
    depthgrab::Install();  // CDVR 1.2.1: scene depth for reconstruction without DLSS / FSR (device / list hooks via taa)
    rdoc::Init();        // RenderDoc only when RenderDoc = 1 (development)
    camscan::Init();
    if (mh == MH_OK || mh == MH_ERROR_ALREADY_INITIALIZED) { fppresets::Install(); camhook::Install(); stereo_render::Install(); qpcprobe::Install(); aim::Install(); letterbox::Install(); }  // main view getter (signature) + test yaw     // dev: cdvr_camscan.trigger -> projection matrices in memory
    if (!g_config.vrOutput) {
        LOG("VROutput=0: no OpenXR (capture mode)");
        return 0;
    }
    if (!hooks::InstallDxgiHooks()) LOG("ERROR: DXGI hooks failed to install; VR disabled");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        ResolveDxgi();  // must be ready before the game's first CreateDXGIFactory call
        HANDLE t = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
