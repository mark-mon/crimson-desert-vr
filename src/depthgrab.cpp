#include "depthgrab.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <unordered_map>

#include "config.h"
#include "log.h"
#include "stereo_render.h"
#include "taa.h"
#include "vr_shared.h"

namespace depthgrab {
namespace {

struct Dsv { ID3D12Resource* res; DXGI_FORMAT fmt; UINT64 w; UINT h; };
std::unordered_map<SIZE_T, Dsv> g_dsv;      // DSV CPU handle -> resource (weak: the game owns it)
std::mutex g_m;
std::atomic<unsigned> g_tw{0}, g_th{0};
ID3D12Resource* g_copy = nullptr;
DXGI_FORMAT g_copyFmt = DXGI_FORMAT_UNKNOWN, g_srvFmt = DXGI_FORMAT_UNKNOWN;
UINT64 g_cw = 0;
UINT g_ch = 0;
std::atomic<ULONGLONG> g_at{0};
std::atomic<long> g_grabs{0}, g_views{0};
std::atomic<unsigned long long> g_lastFrame{~0ull};
// 1.3.2 (GOTGVR 0.6.97 "Depth"): the main depth is also copied at every barrier that takes it out of DEPTH_WRITE, so
// the copy at Present is THIS frame's depth (the clear-time copy is last frame's: depth and picture disagreed on
// everything that moved - the "weird, inconsistent" depth). Only the last copy of a frame is used.
std::atomic<ID3D12Resource*> g_main{nullptr};
std::atomic<unsigned long long> g_lastBarrierFrame{0};
std::atomic<long> g_barrierCopies{0};
char g_status[96] = "no depth yet";

DXGI_FORMAT Typeless(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
        return DXGI_FORMAT_R32G8X24_TYPELESS;
    case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return DXGI_FORMAT_R24G8_TYPELESS;
    case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_R16_UNORM: return DXGI_FORMAT_R16_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}
DXGI_FORMAT SrvOf(DXGI_FORMAT t) {
    switch (t) {
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

using CreateDsv_t = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_DEPTH_STENCIL_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using Barrier_t = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
using ClearDsv_t = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CLEAR_FLAGS, FLOAT, UINT8, UINT, const D3D12_RECT*);

void STDMETHODCALLTYPE Hk_CreateDsv(ID3D12Device* dev, ID3D12Resource* res, const D3D12_DEPTH_STENCIL_VIEW_DESC* d, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    auto orig = reinterpret_cast<CreateDsv_t>(taa::OrigListFn(dev, 21));
    if (!orig) return;   // cannot happen with a hooked vtable; never call through a wrong function
    orig(dev, res, d, h);
    if (!res) return;
    const D3D12_RESOURCE_DESC rd = res->GetDesc();
    if (rd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || rd.Width < 640 || rd.SampleDesc.Count != 1) return;
    std::lock_guard<std::mutex> l(g_m);
    if (g_dsv.size() > 4096) g_dsv.clear();
    g_dsv[h.ptr] = Dsv{res, rd.Format, rd.Width, rd.Height};
    ++g_views;
}

// the copy texture for this depth buffer (g_m held)
bool EnsureCopy(ID3D12Resource* res, DXGI_FORMAT fmt) {
    const DXGI_FORMAT t = Typeless(fmt);
    if (t == DXGI_FORMAT_UNKNOWN) return false;
    const D3D12_RESOURCE_DESC sd = res->GetDesc();
    if (sd.MipLevels != 1 || sd.DepthOrArraySize != 1) return false;  // the copy needs the same layout
    if (g_copy && g_cw == sd.Width && g_ch == sd.Height && g_copyFmt == t) return true;
    ID3D12Device* dev = nullptr;
    if (FAILED(res->GetDevice(IID_PPV_ARGS(&dev))) || !dev) return false;
    D3D12_RESOURCE_DESC rd = sd;
    rd.Format = t;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    ID3D12Resource* c = nullptr;
    const HRESULT hr = dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&c));
    dev->Release();
    if (FAILED(hr) || !c) { LOG("Depth grab: copy texture %llu x %u failed (0x%08lX)", (unsigned long long)sd.Width, sd.Height, hr); return false; }
    // the old copy may still be read by a frame in flight: kept (a resize is rare)
    g_copy = c;
    g_cw = sd.Width; g_ch = sd.Height; g_copyFmt = t; g_srvFmt = SrvOf(t);
    c->SetName(L"cdvr scene depth copy");
    LOG("Depth grab: the scene depth %llu x %u (format %d) is copied at its depth barriers (same frame) and before each clear",
        (unsigned long long)sd.Width, sd.Height, (int)fmt);
    return true;
}

// copy the depth while it is in DEPTH_WRITE (sub: the barrier's subresource; ALL = every plane). The game's own
// barriers are issued through the ORIGINAL ResourceBarrier (never back into the hook).
void CopyNow(ID3D12GraphicsCommandList* cl, ID3D12Resource* res, UINT sub) {
    auto bar = reinterpret_cast<Barrier_t>(taa::OrigListFn(cl, 26));
    if (!bar) return;
    D3D12_RESOURCE_BARRIER b[1]{};
    b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b[0].Transition.pResource = res;
    b[0].Transition.Subresource = sub;
    b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    bar(cl, 1, b);
    if (sub == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
        cl->CopyResource(g_copy, res);
    } else {
        D3D12_TEXTURE_COPY_LOCATION dst{g_copy, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, src{res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        dst.SubresourceIndex = src.SubresourceIndex = sub;
        cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }
    b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    bar(cl, 1, b);
    g_at = GetTickCount64();
}

void Grab(ID3D12GraphicsCommandList* cl, const Dsv& d) {
    if (!EnsureCopy(d.res, d.fmt)) return;
    CopyNow(cl, d.res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
    if (g_grabs++ == 0) LOG("Depth grab: first scene depth copied");
}

void STDMETHODCALLTYPE Hk_Barrier(ID3D12GraphicsCommandList* cl, UINT n, const D3D12_RESOURCE_BARRIER* bs) {
    ID3D12Resource* main = g_main.load(std::memory_order_relaxed);
    if (main && bs && stereo_render::ReconActive()) {
        for (UINT i = 0; i < n; ++i) {
            const auto& b = bs[i];
            if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || b.Transition.pResource != main ||
                b.Transition.StateBefore != D3D12_RESOURCE_STATE_DEPTH_WRITE || (b.Flags & D3D12_RESOURCE_BARRIER_FLAG_END_ONLY))
                continue;
            const UINT sub = b.Transition.Subresource;
            if (sub != 0 && sub != D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) continue;   // stencil plane: not the depth
            std::lock_guard<std::mutex> l(g_m);
            if (!g_copy || g_copyFmt != Typeless(main->GetDesc().Format)) break;
            CopyNow(cl, main, sub);
            g_lastBarrierFrame = vrs::PresentCount() + 1;
            if (g_barrierCopies++ == 0) LOG("Depth grab: first same-frame depth copy (at the depth's barrier)");
            break;
        }
    }
    if (auto orig = reinterpret_cast<Barrier_t>(taa::OrigListFn(cl, 26))) orig(cl, n, bs);
}

void STDMETHODCALLTYPE Hk_ClearDsv(ID3D12GraphicsCommandList* cl, D3D12_CPU_DESCRIPTOR_HANDLE h, D3D12_CLEAR_FLAGS f, FLOAT depth,
                                   UINT8 st, UINT n, const D3D12_RECT* rects) {
    if ((f & D3D12_CLEAR_FLAG_DEPTH) && n == 0 && stereo_render::ReconActive()) {
        Dsv d{};
        bool have = false;
        {
            std::lock_guard<std::mutex> l(g_m);
            auto it = g_dsv.find(h.ptr);
            if (it != g_dsv.end()) d = it->second, have = true;
        }
        const unsigned tw = g_tw.load(), th = g_th.load();
        // the main view's depth: the render size, once per presented frame (the first clear of it)
        const unsigned long long fr = vrs::PresentCount();
        // the same aspect as the render target and at least a third of its width (the game may render at a lower
        // resolution and upscale with its own TAA); shadow maps and other views have other sizes
        const bool sizeOk = have && tw && th && d.w <= tw && d.w * 3 >= tw &&
                            fabs((double)d.w / (double)d.h - (double)tw / (double)th) < 0.01 * (double)tw / (double)th;
        if (sizeOk && g_lastFrame.exchange(fr) != fr) {
            g_main = d.res;   // the main view's depth: its barriers are watched (Hk_Barrier)
            // self-check: the clear-time copy (last frame's depth) only while the barrier copies are missing
            if (g_lastBarrierFrame.load() + 2 < fr + 1) {
                std::lock_guard<std::mutex> l(g_m);
                Grab(cl, d);
            } else {
                std::lock_guard<std::mutex> l(g_m);
                EnsureCopy(d.res, d.fmt);
            }
        }
    }
    if (auto orig = reinterpret_cast<ClearDsv_t>(taa::OrigListFn(cl, 47))) orig(cl, h, f, depth, st, n, rects);
}

}  // namespace

void Install() {
    // 1.3.5: only for stereo reconstruction, which is removed from the release: no depth hooks at all
    if (!vr::g_config.reconSceneDepth || vr::g_config.vrMode != 4) return;
    taa::HookDeviceSlot(21, (void*)&Hk_CreateDsv);   // ID3D12Device::CreateDepthStencilView
    taa::HookListSlot(47, (void*)&Hk_ClearDsv);      // ID3D12GraphicsCommandList::ClearDepthStencilView
    taa::HookListSlot(26, (void*)&Hk_Barrier);       // ID3D12GraphicsCommandList::ResourceBarrier (same-frame copies)
    LOG("Depth grab: hooks registered (reconstruction depth without an upscaler)");
}

void SetTarget(unsigned w, unsigned h) { g_tw = w; g_th = h; }

bool Latest(ID3D12Resource** res, DXGI_FORMAT* srvFmt, unsigned* w, unsigned* h, unsigned maxAgeMs) {
    std::lock_guard<std::mutex> l(g_m);
    if (!g_copy || GetTickCount64() - g_at.load() > maxAgeMs) return false;
    *res = g_copy; *srvFmt = g_srvFmt; *w = (unsigned)g_cw; *h = g_ch;
    return true;
}

const char* Status() {
    snprintf(g_status, sizeof(g_status), "depth %ld same-frame / %ld clear copies (%ld views)", g_barrierCopies.load(), g_grabs.load(), g_views.load());
    return g_status;
}

}  // namespace depthgrab
