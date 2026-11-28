// CDVR 1.1: the mouse for the VR panel, the keyboard / mouse kept from the game while the panel is open, and mouse-wheel
// injection for first person.
//
// Crimson Desert reads the mouse and the keyboard through Raw Input (it imports GetRawInputData, no DirectInput device
// for them), so the import of GetRawInputData is redirected (the same import-table method as the XInput hook):
//   * panel open: every mouse report's motion, wheel and buttons go to the panel (vrkit::input::MouseFeed) and the game
//     gets "no motion, nothing pressed" (releases are kept, so nothing stays held); key presses are taken away from the
//     game too (key releases pass),
//   * first person: the camera zoom steps are sent as wheel reports. With the game window in front they are sent
//     through SendInput (the system's own raw input); otherwise a WM_INPUT with a handle of ours is posted and answered
//     here.
// When the game's raw mouse is not reporting (another input path), the desktop pointer's motion feeds the panel.
#include "rawinput_hook.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <cstdlib>

#include "log.h"
#include "vrkit_input.h"
#include "vrkit_menu_core.h"

namespace rawinput {
namespace {

using GetRawInputData_t = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using RegisterRawInputDevices_t = BOOL(WINAPI*)(PCRAWINPUTDEVICE, UINT, UINT);
GetRawInputData_t o_GetRawInputData = nullptr;
RegisterRawInputDevices_t o_Register = nullptr;
std::atomic<HWND> g_target{nullptr};
std::atomic<LONG> g_mouseAt{0};          // ms of the last mouse report the game read
std::atomic<long> g_reads{0}, g_blockedMouse{0}, g_blockedKeys{0}, g_injected{0};
int g_buttons = 0;                        // left / right as the panel sees them (bit 0 / 1)
LONG g_absX = 0, g_absY = 0; bool g_haveAbs = false;
constexpr uintptr_t kFakeBase = 0x7CD00000;   // HRAWINPUT values of our own wheel reports
std::atomic<long> g_fakeWheel[16];
std::atomic<long> g_fakeDx[16], g_fakeDy[16];   // head steering: motion of our own reports
std::atomic<LONG> g_userMoveAt{0}, g_attackAt{0};  // the player's own mouse motion / attack buttons (ms)
std::atomic<unsigned> g_fakeSeq{0};
HANDLE g_lastMouseDevice = nullptr;

inline LONG NowMs() { ULONGLONG t = 0; QueryUnbiasedInterruptTime(&t); return (LONG)(t / 10000); }
inline bool PanelOpen() { return vrkit::menu::core::IsOpen(); }

UINT WINAPI Hk_GetRawInputData(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    const uintptr_t hv = reinterpret_cast<uintptr_t>(h);
    if (hv >= kFakeBase && hv < kFakeBase + 16 && cmd == RID_INPUT) {   // our own wheel report
        if (!size) return (UINT)-1;
        const UINT need = sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE);
        if (!data) { *size = need; return 0; }
        if (*size < need) return (UINT)-1;
        RAWINPUT* ri = static_cast<RAWINPUT*>(data);
        memset(ri, 0, need);
        ri->header.dwType = RIM_TYPEMOUSE;
        ri->header.dwSize = need;
        ri->header.hDevice = g_lastMouseDevice;
        ri->data.mouse.usFlags = MOUSE_MOVE_RELATIVE;
        const long wv = g_fakeWheel[hv - kFakeBase].load();
        ri->data.mouse.usButtonFlags = wv ? RI_MOUSE_WHEEL : 0;
        ri->data.mouse.usButtonData = (USHORT)(SHORT)wv;
        ri->data.mouse.lLastX = g_fakeDx[hv - kFakeBase].load();
        ri->data.mouse.lLastY = g_fakeDy[hv - kFakeBase].load();
        return need;
    }
    if (hv >= kFakeBase && hv < kFakeBase + 16) {   // RID_HEADER of our report
        if (!size) return (UINT)-1;
        if (!data) { *size = sizeof(RAWINPUTHEADER); return 0; }
        RAWINPUTHEADER* rh = static_cast<RAWINPUTHEADER*>(data);
        memset(rh, 0, sizeof(*rh));
        rh->dwType = RIM_TYPEMOUSE;
        rh->dwSize = sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE);
        rh->hDevice = g_lastMouseDevice;
        return sizeof(RAWINPUTHEADER);
    }
    const UINT r = o_GetRawInputData(h, cmd, data, size, header);
    if (cmd != RID_INPUT || !data || r == (UINT)-1 || r < sizeof(RAWINPUTHEADER)) return r;
    RAWINPUT* ri = static_cast<RAWINPUT*>(data);
    g_reads.fetch_add(1, std::memory_order_relaxed);
    if (ri->header.dwType == RIM_TYPEMOUSE) {
        g_mouseAt = NowMs();
        if (ri->header.hDevice) g_lastMouseDevice = ri->header.hDevice;
        RAWMOUSE& m = ri->data.mouse;
        if (!PanelOpen()) {
            g_haveAbs = false;
            // the player's own mouse (a real device; SendInput reports have no device): head steering pauses while
            // the player turns the camera, attack buttons start combat head steering
            if (ri->header.hDevice) {
                if (m.lLastX || m.lLastY) g_userMoveAt = NowMs();
                if (m.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN)) g_attackAt = NowMs();
            }
            return r;
        }
        int dx = 0, dy = 0, wheel = 0;
        if (m.usFlags & MOUSE_MOVE_ABSOLUTE) {   // remote desktops, tablets: motion from the absolute position
            if (g_haveAbs) { dx = (int)((m.lLastX - g_absX) / 32); dy = (int)((m.lLastY - g_absY) / 32); }
            g_absX = m.lLastX; g_absY = m.lLastY; g_haveAbs = true;
        } else { dx = m.lLastX; dy = m.lLastY; }
        if (m.usButtonFlags & RI_MOUSE_WHEEL) wheel = (SHORT)m.usButtonData;
        if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) g_buttons |= 1;
        if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) g_buttons &= ~1;
        if (m.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN) g_buttons |= 2;
        if (m.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP) g_buttons &= ~2;
        vrkit::input::MouseFeed(dx, dy, wheel);
        vrkit::input::MouseButtonsFeed(g_buttons);
        // the game: no motion, no wheel, no presses - only releases (a button held when the panel opened must not stay held)
        const USHORT ups = RI_MOUSE_BUTTON_1_UP | RI_MOUSE_BUTTON_2_UP | RI_MOUSE_BUTTON_3_UP | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
        m.lLastX = m.lLastY = 0;
        m.usFlags = MOUSE_MOVE_RELATIVE;
        m.usButtonFlags &= ups;
        m.usButtonData = 0;
        g_blockedMouse.fetch_add(1, std::memory_order_relaxed);
    } else if (ri->header.dwType == RIM_TYPEKEYBOARD && PanelOpen()) {
        RAWKEYBOARD& k = ri->data.keyboard;
        if (!(k.Flags & RI_KEY_BREAK)) {   // a press: the game gets an unused key instead (releases pass)
            k.VKey = 0xFF;
            k.MakeCode = 0;
            k.Message = WM_KEYUP;
            k.Flags = RI_KEY_BREAK;
            g_blockedKeys.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return r;
}

BOOL WINAPI Hk_Register(PCRAWINPUTDEVICE devs, UINT n, UINT cb) {
    for (UINT i = 0; devs && i < n; ++i)
        if (devs[i].hwndTarget) g_target = devs[i].hwndTarget;
    static int s_logs = 0;
    if (s_logs++ < 8 && devs)
        for (UINT i = 0; i < n; ++i)
            LOG("Raw input: the game registers usage page 0x%X usage 0x%X flags 0x%X window %p", devs[i].usUsagePage, devs[i].usUsage,
                devs[i].dwFlags, devs[i].hwndTarget);
    return o_Register(devs, n, cb);
}

bool PatchImport(const char* dllName, const char* fn, void* hook, void** orig) {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    bool any = false;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dllName) != 0) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* addrs = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++addrs) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            if (strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, fn)) continue;
            if (reinterpret_cast<void*>(addrs->u1.Function) == hook) { any = true; continue; }
            DWORD old;
            if (!VirtualProtect(&addrs->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) continue;
            if (!*orig) *orig = reinterpret_cast<void*>(addrs->u1.Function);
            addrs->u1.Function = reinterpret_cast<ULONG_PTR>(hook);
            VirtualProtect(&addrs->u1.Function, sizeof(void*), old, &old);
            any = true;
        }
    }
    return any;
}

BOOL CALLBACK FindGameWindow(HWND h, LPARAM p) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT rc;
    GetClientRect(h, &rc);
    if (rc.right - rc.left < 320) return TRUE;
    *reinterpret_cast<HWND*>(p) = h;
    return FALSE;
}
HWND GameWindow() {
    HWND h = g_target.load();
    if (h && IsWindow(h)) return h;
    h = nullptr;
    EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&h));
    return h;
}

}  // namespace

void Install() {
    bool a = PatchImport("user32.dll", "GetRawInputData", (void*)&Hk_GetRawInputData, (void**)&o_GetRawInputData);
    bool b = PatchImport("user32.dll", "RegisterRawInputDevices", (void*)&Hk_Register, (void**)&o_Register);
    if (!o_GetRawInputData) o_GetRawInputData = &GetRawInputData;
    if (!o_Register) o_Register = &RegisterRawInputDevices;
    LOG("Raw input: GetRawInputData import %s, RegisterRawInputDevices import %s - the mouse drives the VR panel while it is open",
        a ? "redirected" : "NOT found", b ? "redirected" : "NOT found");
}

long MsSinceUserMouseMove() { return NowMs() - g_userMoveAt.load(); }
long MsSinceMouseAttack() { const LONG a = g_attackAt.load(); return a ? NowMs() - a : 0x7FFFFFFF; }

bool InjectMouseMove(int dx, int dy) {
    if (!dx && !dy) return true;
    if (PanelOpen()) return false;   // never while the panel has the mouse (the pointer would move on its own)
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {   // in front: relative motion through the system's raw input (no device handle)
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        in.mi.dx = dx;
        in.mi.dy = dy;
        return SendInput(1, &in, sizeof(INPUT)) == 1;
    }
    HWND w = GameWindow();
    if (!w || !g_lastMouseDevice) return false;
    const unsigned slot = g_fakeSeq.fetch_add(1) % 16;
    g_fakeWheel[slot] = 0;
    g_fakeDx[slot] = dx;
    g_fakeDy[slot] = dy;
    return PostMessageW(w, WM_INPUT, RIM_INPUT, (LPARAM)(kFakeBase + slot)) != 0;
}

bool GameMouseReporting() { return NowMs() - g_mouseAt.load() < 400; }

// Present thread, while the panel is open: when the game's raw mouse has not reported for a while, the desktop
// pointer's motion feeds the panel (the pointer is held in the middle of the screen so it never stops at an edge).
void PanelFrame(bool open) {
    static bool was = false;
    static POINT centre = {};
    if (!open) { was = false; return; }
    POINT p;
    if (!GetCursorPos(&p)) return;
    if (!was) {
        was = true;
        centre.x = GetSystemMetrics(SM_CXSCREEN) / 2;
        centre.y = GetSystemMetrics(SM_CYSCREEN) / 2;
        if (!GameMouseReporting()) SetCursorPos(centre.x, centre.y);
        return;
    }
    // 1.2.0: this fallback ran whenever the raw mouse was idle for 0.4 s - and the game keeps putting the desktop pointer
    // back to its own window centre (not the screen centre), so the panel pointer drifted on its own. Now it is used
    // only when the game's raw mouse has never reported, and it follows the pointer's own motion, not an offset.
    if (g_mouseAt.load() != 0) { was = false; return; }
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != GetCurrentProcessId()) return;   // not ours to move
    const int dx = p.x - centre.x, dy = p.y - centre.y;
    if ((dx || dy) && abs(dx) < 400 && abs(dy) < 400) vrkit::input::MouseFeed(dx, dy, 0);
    SetCursorPos(centre.x, centre.y);
}

bool InjectWheel(int notches, bool quiet) {
    if (!notches) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const int n = notches < 0 ? -notches : notches, sign = notches < 0 ? -1 : 1;
    g_injected.fetch_add(n);
    if (pid == GetCurrentProcessId()) {   // in front: the system's own raw input (as a real wheel)
        INPUT in[32] = {};
        const int k = n > 32 ? 32 : n;
        for (int i = 0; i < k; ++i) {
            in[i].type = INPUT_MOUSE;
            in[i].mi.dwFlags = MOUSEEVENTF_WHEEL;
            in[i].mi.mouseData = (DWORD)(sign * WHEEL_DELTA);
        }
        const UINT sent = SendInput((UINT)k, in, sizeof(INPUT));
        if (!quiet) LOG("Raw input: %d wheel notch(es) %s sent (SendInput %u)", k, sign > 0 ? "up" : "down", sent);
        return sent == (UINT)k;
    }
    HWND w = GameWindow();   // not in front (headset software has the focus): a WM_INPUT of our own
    if (!w) { LOG("Raw input: no game window for the wheel"); return false; }
    for (int i = 0; i < n; ++i) {
        const unsigned slot = g_fakeSeq.fetch_add(1) % 16;
        g_fakeWheel[slot] = sign * WHEEL_DELTA;
        g_fakeDx[slot] = 0;
        g_fakeDy[slot] = 0;
        PostMessageW(w, WM_INPUT, RIM_INPUT, (LPARAM)(kFakeBase + slot));
    }
    if (!quiet) LOG("Raw input: %d wheel notch(es) %s posted to the game window (not in front)", n, sign > 0 ? "up" : "down");
    return true;
}

void Report() {
    const long r = g_reads.exchange(0), m = g_blockedMouse.exchange(0), k = g_blockedKeys.exchange(0);
    if (m || k) LOG("Raw input: %ld game reads; kept from the game while the VR panel was open: mouse %ld, key presses %ld", r, m, k);
}

}  // namespace rawinput
