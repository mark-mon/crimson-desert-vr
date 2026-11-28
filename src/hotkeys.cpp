// CDVR 1.1 hotkeys (VR panel tab "Hotkeys"), after GOTGVR's hotkeys.cpp and with the same defaults where Crimson Desert
// allows: Insert / L3+R3 the panel, F9 recenter, Delete screenshot, F6 flat screen, F7 HUD, End first person, F8 VR mode.
// (GOTGVR also recenters on Space; Space is Crimson Desert's jump / dodge, so it is not bound here - bind it on the tab if
// you want it.)
// Every mod function that is worth a button has one keyboard key (Ctrl / Shift / Alt allowed) and one gamepad combination
// (1-3 buttons, triggers count as buttons). Bindings are options of their own ("hotkey_<name> = <key> | <pad>" in
// cdvr_config.txt), set in the panel by pressing the new key / buttons.
//   * keyboard: only while the game window is in front (typing elsewhere does not trigger anything),
//   * gamepad: every connected XInput pad, also without focus; a combination of 2+ buttons is hidden from the game while
//     it is held,
//   * while the panel is open: keyboard hotkeys work, gamepad hotkeys do not (the pad drives the panel); while a
//     binding is being captured, nothing fires.
// Polled every 5 ms on a thread of its own; the functions run on the present thread (menu_options::PerFrame).
#include "hotkeys.h"

#include <windows.h>

#include <cstring>
#include <string>
#include <vector>

#include "config.h"
#include "fp.h"
#include "log.h"
#include "menu_options.h"
#include "shot.h"
#include "vrkit_input.h"
#include "vrkit_menu_core.h"
#include "vrkit_options.h"
#include "xr_screen.h"

namespace hotkeys {
namespace {
enum Kind { Fn, Toggle, StepUp, StepDown, RunAction };
struct Hk {
    const char* key;       // config key
    const char* label;     // panel text
    const char* group;     // section in the tab
    const char* def;       // default binding ("none | none" = unbound)
    Kind kind; const char* target;   // Toggle / Step*: option key; RunAction: action label
    void (*fn)();
    const char* help;
    std::string value;     // current binding text
    vrkit::input::Binding b;
};

void Flat() {   // F6: the flat virtual screen until pressed again (the VR mode is kept)
    static int s_prev = 4;
    if (vr::g_config.vrMode != 0) { s_prev = vr::g_config.vrMode; menu_options::SetVrMode(0); LOG("hotkeys: flat screen held"); }
    else { menu_options::SetVrMode(s_prev && s_prev != 4 ? s_prev : 2); LOG("hotkeys: flat screen released"); }
}
void Hud() { const bool h = !xr::HudHidden(); xr::SetHudHidden(h); LOG("hotkeys: HUD panel %s", h ? "hidden" : "shown"); }
void CycleMode() {   // Native -> Mono -> Flat -> Native (1.3.5: no reconstruction)
    const int m = vr::g_config.vrMode;
    menu_options::SetVrMode(m == 2 || m == 4 ? 1 : m == 1 ? 0 : 2);
}

Hk g_hk[] = {
    // the panel: handled by vrkit (its open / close key and pad combination are set from this binding)
    { "hotkey_menu", "VR panel open / close", "Mod", "INSERT | L3+R3", Fn, nullptr, nullptr,
      "Opens and closes this panel. The pad combination is held for a moment." },
    { "hotkey_recenter", "Recenter view", "Mod", "F9 | none", Fn, nullptr, [] { xr::RequestRecenter(); }, "Puts the view, the screen and the HUD in front of you." },
    { "hotkey_recenter_2", "Recenter view (second binding)", "Mod", "none | none", Fn, nullptr, [] { xr::RequestRecenter(); },
      "A second binding for recentering (GOTGVR uses Space; in Crimson Desert Space is jump / dodge)." },
    { "hotkey_screenshot", "Screenshot", "Mod", "DELETE | none", Fn, nullptr, [] { shot::Request(); },
      "Saves the headset image as a PNG in CDVR\\screenshots next to the game (Screen tab: left eye or both eyes)." },
    { "hotkey_flat", "Flat screen on / off", "Mod", "F6 | none", Fn, nullptr, Flat, "Shows the flat virtual screen until pressed again." },
    { "hotkey_hud", "HUD panel on / off", "Mod", "F7 | none", Fn, nullptr, Hud, "Hides / shows the HUD panel (the game's HUD in VR)." },
    { "hotkey_first_person", "First person on / off", "Mod", "END | none", Fn, nullptr, [] { fp::Toggle(); },
      "The camera in the character's head (zoomed fully in on the first-person camera presets) / back to third person." },
    { "hotkey_fp_rezoom", "First person: zoom in again", "Mod", "none | none", Fn, nullptr, [] { fp::Reassert(); },
      "Sends the zoom-in again (if the game zoomed the camera back out)." },
    // VR mode
    { "hotkey_vr_mode", "Cycle VR mode", "VR mode", "F8 | none", Fn, nullptr, CycleMode, "Native -> Mono -> Flat." },
    { "hotkey_mode_recon", "VR mode: stereo reconstruction", "VR mode", "none | none", Fn, nullptr, [] { menu_options::SetVrMode(4); }, "" },
    { "hotkey_mode_native", "VR mode: native stereo", "VR mode", "none | none", Fn, nullptr, [] { menu_options::SetVrMode(2); }, "" },
    { "hotkey_mode_mono", "VR mode: mono (head-tracked)", "VR mode", "none | none", Fn, nullptr, [] { menu_options::SetVrMode(1); }, "" },
    { "hotkey_mode_flat", "VR mode: flat screen", "VR mode", "none | none", Fn, nullptr, [] { menu_options::SetVrMode(0); }, "" },
    { "hotkey_world_scale_up", "World scale +", "VR mode", "none | none", StepUp, "WorldScale", nullptr, "One step of the World scale setting." },
    { "hotkey_world_scale_down", "World scale -", "VR mode", "none | none", StepDown, "WorldScale", nullptr, "" },
    { "hotkey_ipd_up", "Depth strength +", "VR mode", "none | none", StepUp, "ReconParallax", nullptr, "Reconstruction: the rebuilt eyes' distance." },
    { "hotkey_ipd_down", "Depth strength -", "VR mode", "none | none", StepDown, "ReconParallax", nullptr, "" },
    // camera
    { "hotkey_head_aim", "Head aim on / off", "Camera", "none | none", Toggle, "HeadAim", nullptr, "" },
    { "hotkey_decoupled_pitch", "Decoupled pitch on / off", "Camera", "none | none", Toggle, "DecoupledPitch", nullptr, "" },
    { "hotkey_head_steer_fp", "Head steering in first person on / off", "Camera", "none | none", Toggle, "HeadAimFirstPerson", nullptr,
      "The character, weapon and movement turn to where you look while in first person." },
    { "hotkey_head_steer_combat", "Head steering in combat on / off", "Camera", "none | none", Toggle, "HeadAimCombat", nullptr,
      "Attacks go where you look for a few seconds after each attack input." },
    { "hotkey_fp_eye_fwd", "First person: eye forward", "Camera", "none | none", StepUp, "FpEyeForward", nullptr, "" },
    { "hotkey_fp_eye_back", "First person: eye back", "Camera", "none | none", StepDown, "FpEyeForward", nullptr, "" },
    { "hotkey_fp_eye_up", "First person: eye up", "Camera", "none | none", StepUp, "FpOffsetY", nullptr, "" },
    { "hotkey_fp_eye_down", "First person: eye down", "Camera", "none | none", StepDown, "FpOffsetY", nullptr, "" },
    { "hotkey_reset_camera", "Reset camera offsets", "Camera", "none | none", RunAction, "Reset camera offsets", nullptr, "" },
    { "hotkey_cam_up", "Camera up", "Camera", "none | none", StepUp, "CameraOffsetY", nullptr, "" },
    { "hotkey_cam_down", "Camera down", "Camera", "none | none", StepDown, "CameraOffsetY", nullptr, "" },
    { "hotkey_cam_fwd", "Camera forward", "Camera", "none | none", StepUp, "CameraOffsetZ", nullptr, "" },
    { "hotkey_cam_back", "Camera back", "Camera", "none | none", StepDown, "CameraOffsetZ", nullptr, "" },
    { "hotkey_fp_bob", "First person: head bob filter more", "Camera", "none | none", StepUp, "FpBobFilter", nullptr, "" },
    // HUD / graphics
    { "hotkey_hud_anchor", "HUD anchor (head / room)", "HUD and graphics", "none | none", Toggle, "HudAnchor", nullptr, "" },
    { "hotkey_dlss_model", "Cycle DLSS model", "HUD and graphics", "none | none", Toggle, "DlssPreset", nullptr, "" },
    { "hotkey_sharpen_up", "Sharpening +", "HUD and graphics", "none | none", StepUp, "LumaSharpen", nullptr, "" },
    { "hotkey_sharpen_down", "Sharpening -", "HUD and graphics", "none | none", StepDown, "LumaSharpen", nullptr, "" },
    { "hotkey_letterbox", "Cutscene black bars on / off", "HUD and graphics", "none | none", Toggle, "RemoveLetterbox", nullptr, "" },
    // performance
    { "hotkey_foveated", "Foveated rendering on / off", "Performance", "none | none", Toggle, "FoveatedRendering", nullptr, "" },
    { "hotkey_fov_dlss", "Foveated DLSS on / off", "Performance", "none | none", Toggle, "FoveatedDlss", nullptr, "" },
    { "hotkey_render_scale_up", "Render resolution +", "Performance", "none | none", StepUp, "RenderScale", nullptr, "" },
    { "hotkey_render_scale_down", "Render resolution -", "Performance", "none | none", StepDown, "RenderScale", nullptr, "" },
    { "hotkey_fps_limit_up", "Frame limiter +", "Performance", "none | none", StepUp, "FpsLimit", nullptr, "" },
    { "hotkey_fps_limit_down", "Frame limiter -", "Performance", "none | none", StepDown, "FpsLimit", nullptr, "" },
    { "hotkey_recon_debug", "Reconstruction: show rebuilt areas", "Performance", "none | none", Toggle, "ReconDebug", nullptr, "" },
};
const int kN = (int)(sizeof g_hk / sizeof *g_hk);

volatile LONG g_queue[64]; volatile LONG g_qHead = 0, g_qTail = 0;   // single producer (key thread), single consumer (present)
void Push(int i) { LONG h = g_qHead; if (h - g_qTail >= 64) return; g_queue[h & 63] = i; InterlockedExchange(&g_qHead, h + 1); }
volatile LONG g_dirty = 1;   // bindings changed: the key thread re-reads them

std::string ConfigValue(const char* key) {
    for (auto& kv : vr::g_config.hotkeys) if (kv.first == key) return kv.second;
    return std::string();
}

void ApplyMenuBinding() {
    vrkit::input::Binding b = g_hk[0].b;
    vrkit::input::Settings s = vrkit::menu::core::Get().input;
    if (!b.vk && !b.pad) { b.vk = VK_INSERT; LOG("hotkeys: the VR panel had no key and no pad binding - Insert kept"); }
    s.keyboardToggleVk = b.vk; s.keyboardToggleMods = b.mods;
    s.chordMask = b.pad; s.chordButtons = 0; s.chordTriggers = false;
    vrkit::input::Configure(s);
}

void Refresh() {
    std::vector<unsigned> combos;
    for (int i = 0; i < kN; i++) {
        g_hk[i].b = vrkit::input::ParseBinding(g_hk[i].value);
        if (i > 0 && g_hk[i].b.pad) combos.push_back(g_hk[i].b.pad);
    }
    vrkit::input::SetHiddenCombos(combos.data(), (int)combos.size());
    InterlockedExchange(&g_dirty, 1);
}

DWORD WINAPI Thread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    struct Cur { int vk, mods; unsigned pad; } cur[64] = {};
    bool keyWas[64] = {}, padWas[64] = {};
    for (;;) {
        Sleep(5);
        if (InterlockedExchange(&g_dirty, 0)) {
            for (int i = 0; i < kN && i < 64; i++) { cur[i] = { g_hk[i].b.vk, g_hk[i].b.mods, g_hk[i].b.pad }; keyWas[i] = padWas[i] = true; }   // new bindings: wait for a release first
        }
        const bool capturing = vrkit::menu::core::IsCapturing(), open = vrkit::menu::core::IsOpen();
        DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        const bool fg = pid == GetCurrentProcessId();
        const int mods = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ? vrkit::input::ModCtrl : 0) | ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? vrkit::input::ModShift : 0) |
                         ((GetAsyncKeyState(VK_MENU) & 0x8000) ? vrkit::input::ModAlt : 0);
        bool anyPad = false; for (int i = 1; i < kN; i++) if (cur[i].pad) { anyPad = true; break; }
        const unsigned pads = anyPad ? vrkit::input::ReadPadsAll() : 0;
        for (int i = 1; i < kN && i < 64; i++) {   // [0] = the panel's own binding (vrkit)
            const bool kd = cur[i].vk && fg && (GetAsyncKeyState(cur[i].vk) & 0x8000) && mods == cur[i].mods;
            const bool pd = cur[i].pad && (pads & cur[i].pad) == cur[i].pad;
            // the panel's own keys (Enter, Backspace, Page Up / Down, Home, arrows) belong to the panel while it is open
            const bool panelKey = open && !cur[i].mods && (cur[i].vk == VK_RETURN || cur[i].vk == VK_BACK || cur[i].vk == VK_PRIOR ||
                                  cur[i].vk == VK_NEXT || cur[i].vk == VK_HOME || (cur[i].vk >= VK_LEFT && cur[i].vk <= VK_DOWN));
            // a pad combination that is part of a larger one being held (LB bound, LB+Y held): only the larger fires
            bool covered = false;
            if (pd && !padWas[i])
                for (int j = 1; j < kN && j < 64; j++)
                    if (j != i && cur[j].pad && (cur[j].pad & cur[i].pad) == cur[i].pad && cur[j].pad != cur[i].pad && (pads & cur[j].pad) == cur[j].pad) { covered = true; break; }
            if (kd && !keyWas[i] && !capturing && !panelKey) Push(i);
            if (pd && !padWas[i] && !capturing && !open && !covered) Push(i);
            keyWas[i] = kd; padWas[i] = pd;
        }
    }
}
} // namespace

void Register(vrkit::Options& o) {
    for (int i = 0; i < kN; i++) {
        Hk& h = g_hk[i];
        std::string v = ConfigValue(h.key);
        h.value = vrkit::input::BindingText(vrkit::input::ParseBinding(v.empty() ? h.def : v));   // tidy ("f8" -> "F8 | none")
        std::string help = std::string(h.help) + (h.help[0] ? " " : "") + (i == 0
            ? "A / Enter / click: press the new key or pad buttons. The VR panel key is always bound (it cannot be unbound)."
            : "A / Enter / click: press the new key or pad buttons. X in front of the keys (Left then A / Enter, or click it): unbind keyboard and pad.");
        auto& op = o.AddHotkey("Hotkeys", h.key, h.label, &h.value, "", [i] { Refresh(); if (i == 0) ApplyMenuBinding(); });
        op.help = help; op.group = h.group;
        if (i == 0) op.noUnbind = true;   // the panel's own key can never be unbound (no X, no clear)
        op.defaultText = vrkit::input::BindingText(vrkit::input::ParseBinding(h.def));
    }
    auto& rd = o.AddAction("Hotkeys", "Restore the default hotkeys", [] {
        auto& all = vrkit::Options::Get().All();
        for (auto& op : all) if (op.type == vrkit::OptType::Hotkey) vrkit::Options::Get().SetValueText(op, op.defaultText);
        LOG("hotkeys: defaults restored");
    }, "Every binding back to the mod's defaults (Insert / L3+R3 panel, F9 recenter, Delete screenshot, F6 flat, F7 HUD, End first person, F8 VR mode).");
    rd.group = "Mod";
    Refresh();
}

void Start() {
    ApplyMenuBinding();
    std::string s;
    for (int i = 0; i < kN; i++) if (g_hk[i].b.vk || g_hk[i].b.pad) { if (!s.empty()) s += ", "; s += std::string(g_hk[i].label) + " = " + g_hk[i].value; }
    LOG("hotkeys: %s", s.c_str());
    HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

void Run() {
    bool saved = false;
    while (g_qTail != g_qHead) {
        const int i = g_queue[g_qTail & 63]; InterlockedIncrement(&g_qTail);
        if (i <= 0 || i >= kN) continue;
        Hk& h = g_hk[i];
        auto& opts = vrkit::Options::Get();
        if (h.kind == Fn) { if (h.fn) h.fn(); LOG("hotkeys: %s", h.label); continue; }
        for (auto& op : opts.All()) {
            const bool match = h.kind == RunAction ? (op.key.empty() && op.label == h.target) : op.key == h.target;
            if (!match) continue;
            if (h.kind == Toggle || h.kind == RunAction) opts.Activate(op);
            else opts.Step(op, h.kind == StepUp ? +1 : -1);
            LOG("hotkeys: %s -> %s", h.label, op.key.empty() ? "done" : opts.ValueText(op).c_str());
            if (!op.key.empty() && !saved && !vrkit::menu::core::IsOpen())   // kept for the next start (the panel saves when it closes)
                saved = opts.Save(vr::g_gameDir + L"\\cdvr_config.txt");
            break;
        }
    }
}

}  // namespace hotkeys
