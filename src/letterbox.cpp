// CDVR: cinematic letterbox removal (see letterbox.h).
//
// The global byte is found through the letterbox depth pass (build of Nov 2026: function exe+0x3F2EC60, byte
// exe+0x723ED48): the function starts with "cmp byte [rip+X], 0 / je" on it. The byte is 1 from start-up on; the
// view-constant builder (exe+0x3EB068B / +0x3EB085A) also reads it. Forcing it to 0 gives the full view in the dream
// cinematic (test 131); the game did not write it back.
#include "letterbox.h"

#include <windows.h>

#include <cstdint>
#include <vector>

#include "camhook.h"
#include "config.h"
#include "log.h"
#include "vr_shared.h"

namespace letterbox {
namespace {

volatile uint8_t* g_gate = nullptr;
int g_gameValue = -1;   // the value the game set (restored when the option is turned off)
int g_force = -2;       // dev trigger: -2 = follow the option, -1 = game value, 0 / 1 = forced

void Write(uint8_t v) {
    DWORD old;
    if (VirtualProtect((void*)g_gate, 1, PAGE_READWRITE, &old)) { *g_gate = v; VirtualProtect((void*)g_gate, 1, old, &old); }
}

DWORD WINAPI Thread(LPVOID) {
    const char* kFn = "48 89 5C 24 10 44 88 4C 24 20 48 89 4C 24 08 55 56 57 41 56 41 57 48 83 EC 30 49 8B E8 "
                      "48 8B 42 50 48 8B 08 80 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 83 79 20 00 0F 84";
    uintptr_t fn = 0;
    for (int attempt = 0; attempt < 60 && !fn; ++attempt) {
        Sleep(attempt ? 1000 : 4000);
        auto hits = camhook::FindPatternAny({kFn, "48 89 5C 24 10 44 88 4C 24 20 48 89 4C 24 08 55 56 57 41 56 41 57 48 83 EC ?? 49 8B E8 "
                                                       "48 8B 42 ?? 48 8B 08 80 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 83 79 ?? 00 0F 84"}, "letterbox pass");
        if (hits.size() == 1) fn = hits[0];
        else if (hits.size() > 1) { LOG("Letterbox: %zu matches for the letterbox pass - cinematic bars stay", hits.size()); return 0; }
    }
    if (!fn) { LOG("Letterbox: letterbox pass not found - cinematic bars stay"); return 0; }
    int32_t rel = 0; SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (void*)(fn + 0x26), &rel, 4, &got) || got != 4) { LOG("Letterbox: cannot read the pass"); return 0; }
    g_gate = (volatile uint8_t*)(fn + 0x24 + 7 + rel);
    const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    LOG("Letterbox: switch byte exe+0x%llX (pass exe+0x%llX) = %d, RemoveLetterbox %d", (unsigned long long)((uintptr_t)g_gate - base),
        (unsigned long long)(fn - base), (int)*g_gate, (int)vr::g_config.removeLetterbox);

    wchar_t trig[MAX_PATH];
    GetModuleFileNameW(nullptr, trig, MAX_PATH);
    if (wchar_t* sl = wcsrchr(trig, L'\\')) wcscpy_s(sl + 1, trig + MAX_PATH - (sl + 1), L"cdvr_letterbox.trigger");
    int lastWant = -1;
    g_gameValue = *g_gate;
    for (;;) {
        // dev: cdvr_letterbox.trigger "0" / "1" = the option, "g" / "G" = byte forced 0 / 1, "h" = game value, "o" = option again
        if (HANDLE h = CreateFileW(trig, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr); h != INVALID_HANDLE_VALUE) {
            char b[4] = {}; DWORD n = 0;
            ReadFile(h, b, 1, &n, nullptr); CloseHandle(h); DeleteFileW(trig);
            if (n && (b[0] == '0' || b[0] == '1')) { vr::g_config.removeLetterbox = b[0] == '1'; g_force = -2; LOG("Letterbox: dev trigger -> RemoveLetterbox %c", b[0]); }
            else if (n) { g_force = b[0] == 'g' ? 0 : b[0] == 'G' ? 1 : b[0] == 'h' ? -1 : -2; LOG("Letterbox: dev trigger '%c' -> mode %d", b[0], g_force); }
        }
        const int v = *g_gate;
        const int want = g_force >= -1 ? g_force : (vr::g_config.removeLetterbox ? 0 : -1);
        if (want < 0 && lastWant < 0) g_gameValue = v;                       // not forcing: follow the game's value
        if (want >= 0) { if (v != want) Write((uint8_t)want); }
        else if (lastWant >= 0 && g_gameValue >= 0) Write((uint8_t)g_gameValue);   // option just turned off: give it back
        if (want != lastWant) LOG("Letterbox: cinematic bars %s (switch byte %d, game value %d)", want == 0 ? "removed" : want == 1 ? "forced on" : "as the game sets them",
                                  (int)*g_gate, g_gameValue);
        lastWant = want;
        Sleep(want == 0 ? 250 : 1000);
    }
}

}  // namespace

void Install() {
    if (HANDLE h = CreateThread(nullptr, 0, &Thread, nullptr, 0, nullptr)) CloseHandle(h);
}

}  // namespace letterbox
