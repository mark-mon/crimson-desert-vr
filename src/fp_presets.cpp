#include "fp_presets.h"

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "MinHook.h"
#include "camhook.h"
#include "compat.h"
#include "config.h"
#include "fp_presets_xform.h"
#include "log.h"

namespace fppresets {
namespace {

using Parse_t = void*(__fastcall*)(void*, void*, void**, uint8_t, void*);
Parse_t o_Parse = nullptr;
uintptr_t g_ret = 0;                    // return address of the parse call in the camera preset loader
std::atomic<int> g_files{0};
std::atomic<bool> g_applied{false}, g_init{false};
char g_status[160] = "waiting for the game's camera presets";

size_t SafeLen(const char* p, size_t cap) {
    __try {
        return strnlen(p, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void* __fastcall Hk_Parse(void* doc, void* out, void** buf, uint8_t mode, void* a5) {
    if ((uintptr_t)_ReturnAddress() != g_ret || !buf || !*buf || !vr::g_config.fpBuiltIn) return o_Parse(doc, out, buf, mode, a5);
    const char* text = static_cast<const char*>(*buf);
    const uint64_t sz = reinterpret_cast<const uint64_t*>(buf)[1];
    const size_t n = SafeLen(text, sz > 0 && sz < (64u << 20) ? (size_t)sz + 1 : (16u << 20));
    if (n < 64) return o_Parse(doc, out, buf, mode, a5);
    std::string in(text, n);
    if (in.find("<Player_") == std::string::npos) return o_Parse(doc, out, buf, mode, a5);
    const auto& c = vr::g_config;
    XformOptions o;
    o.bone = c.fpBone == 1 ? "Bip01 Head" : "B_face_com";
    o.meshCut = c.fpHideHead ? -0.06f : 0.f;
    // 1.3.5: never InitLevel 0. It made level 0 the start of EVERY player preset, so each preset switch (combat, aim,
    // mount, after a cutscene) went back into first person even with First person off: first person only by the switch
    o.initFirstPerson = false;
    XformStats st{};
    std::string r;
    try {
        r = Transform(in, o, &st);
    } catch (...) {
        LOG("First person (built in): preset rewrite failed - the game's own presets are used");
        return o_Parse(doc, out, buf, mode, a5);
    }
    const int file = g_files.fetch_add(1);
    LOG("First person (built in): camera preset file %d: %d presets, %d made first person (%d level 0 rewritten, %d added, %d already "
        "first person), %d look-ahead offsets 0; %zu -> %zu bytes%s",
        file, st.presets, st.changed, st.levelsRewritten, st.levelsAdded, st.alreadyFp, st.velocity, n, r.size(),
        o.initFirstPerson ? ", starting in first person" : "");
    if (r == in) return o_Parse(doc, out, buf, mode, a5);
    // the parse is in place and the document may point into the text: our copy is never freed (a few hundred KB, once)
    char* mine = static_cast<char*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, r.size() + 64));
    if (!mine) return o_Parse(doc, out, buf, mode, a5);
    memcpy(mine, r.data(), r.size());
    void* saved = *buf;
    *buf = mine;
    void* ret = o_Parse(doc, out, buf, mode, a5);
    *buf = saved;   // the game frees its own buffer as usual
    if (st.changed) {
        g_applied = true;
        if (o.initFirstPerson) g_init = true;
        snprintf(g_status, sizeof(g_status), "built in: %d camera presets in first person", st.changed);
    }
    return ret;
}

DWORD WINAPI Thread(LPVOID) {
    // the loader's call of the XML parse: mov [rsp+20h],rsi; mov r9b,2; lea r8,[rbp-80h]; lea rdx,[rbp+0D0h];
    // lea rcx,[rbp-40h]; call Parse; cmp qword [rbp+0D0h],0   (build 26776744: exe+0xC3F4D7)
    const ULONGLONG t0 = GetTickCount64();
    for (int attempt = 0; attempt < 600; ++attempt) {
        auto hits = camhook::FindPatternAny({"48 89 74 24 20 41 B1 02 4C 8D 45 80 48 8D 95 D0 00 00 00 48 8D 4D C0 E8 ?? ?? ?? ?? 48 83 BD D0 00 00 00 00",
                                             "48 89 74 24 20 41 B1 02 4C 8D 45 ?? 48 8D 95 ?? ?? ?? ?? 48 8D 4D ?? E8 ?? ?? ?? ?? 48 83 BD ?? ?? ?? ?? 00"},
                                            attempt == 0 ? nullptr : "camera preset loader (first person built in)");
        if (hits.size() == 1) {
            const uintptr_t call = hits[0] + 23;
            int32_t rel = 0;
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), (void*)(call + 1), &rel, 4, &got)) return 0;
            g_ret = call + 5;
            void* fn = (void*)(g_ret + rel);
            MH_STATUS a = MH_CreateHook(fn, (void*)&Hk_Parse, (void**)&o_Parse);
            MH_STATUS b = a == MH_OK ? MH_EnableHook(fn) : a;
            const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
            LOG("First person (built in): camera preset loader exe+0x%llX, XML parse exe+0x%llX hooked (%d / %d) after %llu ms",
                (unsigned long long)(hits[0] - base), (unsigned long long)((uintptr_t)fn - base), (int)a, (int)b,
                (unsigned long long)(GetTickCount64() - t0));
            if (b != MH_OK) snprintf(g_status, sizeof(g_status), "hook failed (%d)", (int)b);
            return 0;
        }
        Sleep(attempt < 40 ? 50 : 250);
    }
    snprintf(g_status, sizeof(g_status), "camera preset loader not found (game update?)");
    LOG("First person (built in): camera preset loader NOT FOUND - first person needs a preset mod on this game version");
    return 0;
}

}  // namespace

void Install() {
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}
bool Applied() { return g_applied.load(); }
bool StartedInFirstPerson() { return g_init.load(); }
const char* Status() { return g_status; }

}  // namespace fppresets
