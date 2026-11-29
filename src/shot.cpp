// Screenshots (CDVR 1.1, after GOTGVR's shot.cpp): PNG through the Windows Imaging Component (wincodec, in every Windows
// since Vista - no extra DLL). The present thread only copies the pixels out (xr_screen.cpp); encoding and writing run on
// a worker thread, so taking a shot never costs the headset a frame.
#include "shot.h"

#include <windows.h>
#include <wincodec.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "config.h"
#include "log.h"

namespace shot {
namespace {

struct Job { std::wstring path; std::vector<uint8_t> bgr; unsigned w, h; };

bool PngWriteBgr24(const wchar_t* path, const uint8_t* bgr, unsigned w, unsigned h) {
    HRESULT ci = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    IWICImagingFactory* f = nullptr; IWICStream* st = nullptr; IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr; IPropertyBag2* props = nullptr;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&f))) break;
        if (FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromFilename(path, GENERIC_WRITE))) break;
        if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(st, WICBitmapEncoderNoCache))) break;
        if (FAILED(enc->CreateNewFrame(&fr, &props)) || FAILED(fr->Initialize(props))) break;
        if (FAILED(fr->SetSize(w, h))) break;
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
        if (FAILED(fr->SetPixelFormat(&pf)) || memcmp(&pf, &GUID_WICPixelFormat24bppBGR, sizeof pf)) break;
        const UINT stride = w * 3;
        if (FAILED(fr->WritePixels(h, stride, stride * h, (BYTE*)bgr))) break;
        if (FAILED(fr->Commit()) || FAILED(enc->Commit())) break;
        ok = true;
    } while (0);
    if (props) props->Release();
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    if (f) f->Release();
    if (!ok) DeleteFileW(path);   // no half-written file
    if (SUCCEEDED(ci)) CoUninitialize();
    return ok;
}

DWORD WINAPI Worker(LPVOID p) {
    Job* j = static_cast<Job*>(p);
    const ULONGLONG t0 = GetTickCount64();
    if (PngWriteBgr24(j->path.c_str(), j->bgr.data(), j->w, j->h))
        LOG("Screenshot: %ls saved (%u x %u PNG, %llu ms)", j->path.c_str(), j->w, j->h, GetTickCount64() - t0);
    else
        LOG("Screenshot: %ls FAILED (PNG encoder)", j->path.c_str());
    delete j;
    return 0;
}

inline float Half(uint16_t h) {
    const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? m / 1024.f * 6.103515625e-5f : e == 31 ? 65504.f : ldexpf(1.f + m / 1024.f, (int)e - 15);
    return s ? -v : v;
}
inline uint8_t ToByte(float v, bool encodeSrgb) {
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    if (encodeSrgb) v = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.f / 2.4f) - 0.055f;
    return (uint8_t)(v * 255.f + 0.5f);
}
std::atomic<bool> g_want{false};

}  // namespace

void Request() { g_want = true; LOG("Screenshot: requested"); }
bool Pending() { return g_want.load(); }
bool Take() { return g_want.exchange(false); }

std::wstring NextPath() {
    const std::wstring dir = vr::g_gameDir + L"\\CDVR";
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring sdir = dir + L"\\screenshots";
    CreateDirectoryW(sdir.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[96];
    swprintf(name, 96, L"\\CDVR_%04u-%02u-%02u_%02u-%02u-%02u_%03u.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    return sdir + name;
}

std::wstring g_dumpDir;
std::wstring NewFolder(const wchar_t* prefix) {
    const std::wstring dir = vr::g_gameDir + L"\\CDVR";
    CreateDirectoryW(dir.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[128];
    swprintf(name, 128, L"\\%ls_%04u-%02u-%02u_%02u-%02u-%02u", prefix, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    g_dumpDir = dir + name;
    CreateDirectoryW(g_dumpDir.c_str(), nullptr);
    return g_dumpDir;
}
std::wstring DumpDir() { return g_dumpDir; }

bool SaveAsync(const std::wstring& path, const uint8_t* const* rows, unsigned rowPitch, unsigned w, unsigned h, int format, int nImages) {
    if (!w || !h || nImages < 1) return false;
    Job* j = new Job{path, {}, w * (unsigned)nImages, h};
    j->bgr.resize((size_t)j->w * h * 3);
    const bool bgra = format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
    const bool f16 = format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    const bool r10 = format == DXGI_FORMAT_R10G10B10A2_UNORM;
    for (int img = 0; img < nImages; ++img)
        for (unsigned y = 0; y < h; ++y) {
            const uint8_t* s = rows[img] + (size_t)y * rowPitch;
            uint8_t* d = j->bgr.data() + ((size_t)y * j->w + (size_t)img * w) * 3;
            for (unsigned x = 0; x < w; ++x, d += 3) {
                if (f16) {   // scRGB-style linear float: encode to sRGB
                    const uint16_t* p = reinterpret_cast<const uint16_t*>(s) + (size_t)x * 4;
                    d[2] = ToByte(Half(p[0]), true); d[1] = ToByte(Half(p[1]), true); d[0] = ToByte(Half(p[2]), true);
                } else if (r10) {
                    uint32_t v;
                    memcpy(&v, s + (size_t)x * 4, 4);
                    d[2] = (uint8_t)(((v >> 0) & 1023) >> 2); d[1] = (uint8_t)(((v >> 10) & 1023) >> 2); d[0] = (uint8_t)(((v >> 20) & 1023) >> 2);
                } else {
                    const uint8_t* p = s + (size_t)x * 4;
                    d[0] = bgra ? p[0] : p[2]; d[1] = p[1]; d[2] = bgra ? p[2] : p[0];
                }
            }
        }
    HANDLE t = CreateThread(nullptr, 0, Worker, j, 0, nullptr);
    if (!t) { delete j; return false; }
    CloseHandle(t);
    return true;
}

}  // namespace shot
