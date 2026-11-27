#include "menu_options.h"

#include <windows.h>

#include <cstdio>
#include <string>

#include "version.h"
#include <algorithm>
#include "config.h"
#include "render_features.h"
#include "log.h"
#include "lod_bias.h"
#include "render_size.h"
#include "sl_hooks.h"
#include "vrs.h"
#include "aim.h"
#include "stereo_render.h"
#include "vrkit_menu_d3d12.h"
#include "vrkit_options.h"
#include "xr_screen.h"

namespace menu_options {
namespace {

vrkit::menu::Placement g_place;  // where the menu panel appears (World / Head anchor)
std::string g_vrMode;  // "Flat" / "Mono" / "Native", mirrors g_config.vrMode

const char* ModeName(int m) { return m == 3 ? "AltEye" : m == 2 ? "Native" : m == 1 ? "Mono" : "Flat"; }

void ApplyMode() {
    int m = g_vrMode == "AltEye" ? 3 : g_vrMode == "Native" ? 2 : g_vrMode == "Mono" ? 1 : 0;
    vr::g_config.vrMode = m;
    stereo_render::SetStereoMode(m);
    LOG("Menu: VRMode -> %s", ModeName(m));
}

void LogToMod(const char* m) { LOG("%s", m); }

void Register() {
    using vrkit::Options;
    Options& o = Options::Get();
    if (!o.All().empty()) return;
    auto& c = vr::g_config;
    g_vrMode = ModeName(c.vrMode);

    // ---- VR (CDVR: only what works in Crimson Desert so far; DLSS / foveation / game patches come back when implemented)
    o.AddAction("VR", "Recenter view", [] { xr::RequestRecenter(); },
                "Make the current head position the centre (same as F8).");
    auto& mode = o.AddChoice("VR", "VRMode", "VR mode", &g_vrMode, {"Flat", "Mono", "Native"},
                             "Flat: the game on a screen. Mono: head-tracked, same image in both eyes. Native: each eye "
                             "rendered by the game with its own camera; game frames alternate left / right with the game "
                             "clock held for the right eye (both eyes show the same moment; VR rate = game rate / 2).",
                             [] { ApplyMode(); });
    mode.choiceLabels = {"Flat screen", "Mono (head-tracked)", "Native stereo"};  // Alternate eye removed: crashed the game (user Nov 26)
    o.AddFloat("VR", "RenderScale", "Render resolution", &c.renderScale, 0.f, 2.f, 0.05f, 2,
               "Per-eye resolution in Mono / Native, relative to the headset's recommended size (1.00 = 100 %). "
               "Lower = faster, higher = sharper. 0 = keep the game's own resolution. Applied within a second.");
    o.AddFloat("VR", "WorldScale", "World scale", &c.worldScale, 0.1f, 10.f, 0.05f, 2,
               "Meters of game world per meter of head movement and eye separation. Bigger = you feel smaller.");
    o.AddFloat("VR", "FovScale", "Field of view scale", &c.fovScale, 0.5f, 1.5f, 0.05f, 2,
               "Render a wider (or narrower) view than the headset's.");
    o.AddBool("VR", "PositionTracking", "Head position tracking", &c.positionTracking,
              "Off: only head rotation moves the camera (eye separation stays).");

    // ---- Foveated rendering (VRS)
    o.AddBool("Foveation", "FoveatedRendering", "Foveated rendering", &c.foveatedRendering,
              "Shades the edges of each eye image at a lower rate (variable rate shading): faster, the centre stays "
              "sharp. Mono / Native only.");
    o.AddFloat("Foveation", "FoveatedInner", "Foveated: full-detail radius", &c.foveatedInner, 0.05f, 2.f, 0.05f, 2,
               "Radius of the full-detail centre, as a fraction of the half height of the eye image.");
    o.AddFloat("Foveation", "FoveatedMiddle", "Foveated: half-rate radius", &c.foveatedMiddle, 0.05f, 3.f, 0.05f, 2,
               "Out to this radius shading is at half rate (2x2); beyond it the outer rate below.");
    static std::string s_outer;
    s_outer = c.foveatedOuterRate ? "4x4" : "2x2";
    auto& orate = o.AddChoice("Foveation", "FoveatedOuterRate", "Foveated: outer rate", &s_outer, {"2x2", "4x4"},
                              "Shading rate at the edges: 2x2 (one shade per 4 pixels) or 4x4 (one per 16, fastest).",
                              [] { vr::g_config.foveatedOuterRate = s_outer == "4x4" ? 1 : 0; });
    orate.choiceLabels = {"2x2 (softer)", "4x4 (fastest)"};

    // ---- DLSS and image sharpness
    // User Nov 25: no DLSS quality choice here - the game's own DLSS setting is used (a stale one overrode it).
    static std::string s_preset;
    s_preset = c.dlssPreset == 10 ? "J" : c.dlssPreset == 11 ? "K" : c.dlssPreset == 12 ? "L" : c.dlssPreset == 13 ? "M" : "Default";
    auto& dp = o.AddChoice("DLSS", "DlssPreset", "DLSS model", &s_preset, {"Default", "J", "K", "L", "M"},
                           "DLSS model (preset). Default = the driver's / game's choice. J / K: transformer model "
                           "(DLSS 4). L / M: DLSS 4.5 models. Applied immediately.",
                           [] {
                               const std::string& p = s_preset;
                               vr::g_config.dlssPreset = p == "J" ? 10 : p == "K" ? 11 : p == "L" ? 12 : p == "M" ? 13 : 0;
                               sl_hooks::ReapplyDlssOptions();
                           });
    dp.choiceLabels = {"Default", "J (transformer)", "K (transformer)", "L (DLSS 4.5)", "M (DLSS 4.5)"};
    static std::string s_mv;
    s_mv = c.motionRebuild >= 4 ? "Wind" : c.motionRebuild == 3 ? "Full" : c.motionRebuild == 2 ? "Basic" : "Off";
    auto& mvc = o.AddChoice("DLSS", "MotionRebuild", "Stereo motion vector fix", &s_mv, {"Wind", "Full", "Basic", "Off"},
                            "Native stereo renders left and right on alternate game frames, so the game's motion vectors "
                            "point to the other eye. The fix rebuilds them per eye so DLSS blends each eye with its own "
                            "previous frame (sharper, less ghosting). Full also keeps moving characters right in the "
                            "second eye. Full + wind also adds the motion of things the game animates every rendered frame (grass and leaves in the wind) from both eyes' frames. Off: the game's vectors (for comparison).",
                            [] { vr::g_config.motionRebuild = s_mv == "Wind" ? 4 : s_mv == "Full" ? 3 : s_mv == "Basic" ? 2 : 0; });
    mvc.choiceLabels = {"Full + wind (test)", "Full (recommended)", "Basic", "Off (game vectors)"};
    // JitterSync: no longer in the menu (user Nov 26 saw no difference); always on - it fixed the right-eye flash (build 12)
    o.AddBool("Foveation", "FoveatedDlss", "Foveated DLSS", &c.foveatedDlss,
              "DLSS only on the centre of each eye; the edges get the game's render image (smoothed by a light TAA). "
              "Faster, the centre stays as sharp as before. Needs DLSS on in the game.",
              [] { vr::ApplyFoveatedDlss(); });
    o.AddFloat("Foveation", "FoveatedDlssSize", "Foveated DLSS: centre size", &c.foveatedDlssSize, 0.2f, 1.f, 0.05f, 2,
               "Size of the DLSS centre as a fraction of the eye image (0.60 = 60 % wide and high).",
               [] { vr::ApplyFoveatedDlss(); });
    o.AddBool("Foveation", "FoveatedDlssTaa", "Foveated DLSS: smooth the edges", &c.foveatedDlssTaa,
              "On: the edges are stabilised with a light TAA (less shimmer). Off: plain upscale (cheaper).",
              [] { vr::ApplyFoveatedDlss(); });
    o.AddFloat("DLSS", "LumaSharpen", "Sharpening (LumaSharpen)", &c.lumaSharpen, 0.f, 3.f, 0.05f, 2,
               "Sharpens the image sent to the headset (luma only, like ReShade's LumaSharpen). 0 = off; 0.3 - 0.8 is a "
               "good range. Works with or without DLSS.");

    // ---- Head aim
    o.AddBool("VR", "HeadAim", "Head aim (bow)", &c.headAim,
              "While the bow is drawn, the game's aim follows your head (like Mass Effect Andromeda VR): look at the "
              "target and shoot. Off: the bow aims with the mouse / right stick as usual.");

    {
        static std::string s_trig;
        s_trig = c.headAimTrigger == 1 ? "Key" : c.headAimTrigger == 3 ? "Always" : "Crosshair";
        auto& ht = o.AddChoice("VR", "HeadAimTrigger", "Head aim: active when", &s_trig, {"Crosshair", "Key", "Always"},
                               "The game camera always follows your head. This picks when the HUD centres on your view so its "
                               "crosshair / markers sit on the aim line. Bow crosshair shown: whenever the bow's crosshair (or the "
                               "LB search marker) is on screen - any controller. Q / LT: while LT is held on the gamepad, or Q "
                               "toggles it on the keyboard. Always: all the time (pick objects with your head).",
                               [] { vr::g_config.headAimTrigger = s_trig == "Key" ? 1 : s_trig == "Always" ? 3 : 0; });
        ht.choiceLabels = {"Bow crosshair shown", "Q / LT (bow aim button)", "Always"};
    }

    // ---- Screen (Flat mode, menus, loading) and the HUD panel
    o.AddFloat("Screen", "ScreenDistance", "Screen distance (m)", &c.screenDistance, 0.5f, 20.f, 0.1f, 1,
               "How far away the virtual screen is (applied at the next recenter).", [] { xr::RequestRecenter(); });
    o.AddFloat("Screen", "ScreenWidth", "Screen width (m)", &c.screenWidth, 0.5f, 30.f, 0.1f, 1,
               "Width of the virtual screen.");
    o.AddFloat("Screen", "ScreenVerticalOffset", "Screen height offset (m)", &c.screenVerticalOffset, -3.f, 3.f, 0.05f, 2,
               "Moves the screen up or down (applied at the next recenter).", [] { xr::RequestRecenter(); });
    o.AddBool("Screen", "HudLayer", "HUD on its own panel", &c.hudLayer,
              "The game's HUD (and its menus) float on a panel in front of you instead of being painted into the 3D view.");
    o.AddFloat("Screen", "HudDistance", "HUD distance (m)", &c.hudDistance, 0.3f, 10.f, 0.1f, 1,
               "How far away the HUD panel floats.");
    o.AddFloat("Screen", "HudWidth", "HUD width (m)", &c.hudWidth, 0.2f, 10.f, 0.05f, 2, "Width of the HUD panel.");
    o.AddFloat("Screen", "HudHeight", "HUD height offset (m)", &c.hudHeight, -3.f, 3.f, 0.05f, 2,
               "Moves the HUD panel up or down.");
    o.AddFloat("Screen", "HudAimDistance", "HUD distance while aiming (m)", &c.hudAimDistance, 0.3f, 100.f, 0.5f, 1,
               "While aiming a bow with head aim, the HUD follows your view, centred on the aim, at this distance - far "
               "away so the crosshair is not seen double when you aim at something distant.");
    o.AddFloat("Screen", "HudAimSize", "HUD size while aiming", &c.hudAimSize, 0.2f, 5.f, 0.05f, 2,
               "Size of the HUD while aiming, relative to its normal apparent size (1 = looks as large as normally; "
               "it is scaled up with the distance).");
    o.AddBool("Screen", "ScriptedOnScreen", "Scripted scenes on the screen", &c.scriptedOnScreen,
              "Scenes the game films with its own scripted camera (the dream tunnel after Play, cutscenes) are shown on the "
              "theater screen, fixed in the room, instead of around you. Off: they are rendered in 3D with head tracking "
              "(full-screen effects like the tunnel then stay in front of your eyes).");
    static std::string s_cull;
    s_cull = c.cullingFov == 0.f ? "Game" : "Headset";
    auto& cull = o.AddChoice("VR", "NpcCulling", "Characters at the edge of view", &s_cull, {"Headset", "Game"},
                             "Headset: the game keeps characters (NPCs, animals) drawn across your whole headset view. "
                             "Game: the game's own narrower camera decides, and characters can vanish near the edge of "
                             "your view.",
                             [] { vr::g_config.cullingFov = s_cull == "Game" ? 0.f : -1.f; LOG("Menu: NpcCulling -> %s", s_cull.c_str()); });
    cull.choiceLabels = {"Kept across the headset view", "Game's camera (narrower)"};
    o.AddBool("VR", "RemoveLetterbox", "Cutscenes without black bars", &c.removeLetterbox,
              "On: the black bars at the top and bottom of cinematics are removed and the scene fills your whole view. "
              "Off: the game's letterbox as on a flat screen. Takes effect at once.");
    o.AddBool("VR", "CutsceneHeadAtSource", "Cutscene camera: head at the source", &c.scriptedAtSource,
              "Cinematics and conversations use their own cameras. On: your head pose and eye separation are written into "
              "those cameras themselves, so everything the game draws from them follows. Off: they "
              "are added to the picture's own camera, plus the cutscene stereo fix below. Switch it during a cutscene to compare.");
    o.AddBool("VR", "ScriptedEyeFix", "Cutscene stereo fix", &c.scriptedEyeFix,
              "Cinematics use their own camera. On: the eye separation is also applied everywhere the game reads that "
              "camera's position (the ground and terrain), like in gameplay. Off: only the picture's own camera gets it "
              "(the ground can look far too deep in cutscenes). Switch it while a cutscene plays to compare.");
    static std::string s_hudAnchor;
    s_hudAnchor = c.hudAnchor ? "World" : "Head";
    auto& ha = o.AddChoice("Screen", "HudAnchor", "HUD anchor", &s_hudAnchor, {"Head", "World"},
                           "Head: the HUD panel follows your view. World: it stays in place in the room, in front of where "
                           "you faced at the last recenter (F8 / Recenter view moves it in front of you again).",
                           [] { vr::g_config.hudAnchor = s_hudAnchor == "World" ? 1 : 0; });
    ha.choiceLabels = {"Follows head", "Fixed in room"};

    // ---- Menu panel placement (vrkit): MenuDistance / MenuWidth / MenuOffsetY / MenuAnchor
    vrkit::menu::AddPlacementOptions(o, g_place, "Menu");

    // ---- Diagnostics
    // ---- Effects (user Nov 23): the game's own rendering feature switches, live, to find what looks wrong in stereo
    // likely suspects for "things at the wrong stereo depth" first (temporal / screen-space effects), then the rest
    static const char* kFirst[] = {"TemporalAA", "TemporalAANeighborhoodClamping", "TemporalAAUpsample", "HBAO", "HBAONeighborReuse",
                                   "ShadowAO", "ShadowAOFiltering", "ContactShadow", "NearFieldShadow", "SSSSS", "TreeWind",
                                   "DiffuseGlobalIllumination", "DiffuseGlobalIlluminationFiltering",
                                   "DiffuseGlobalIlluminationScreenSpaceRays", "SpecularGlobalIllumination",
                                   "SpecularGlobalIlluminationFiltering", "GlobalIllumination", "RenderParticipatingMedia",
                                   "PostProcessMotionBlur", "PostProcessDepthOfField", "PostProcessEyeAdaptation"};
    std::vector<render_features::Feature*> order;
    for (const char* n : kFirst)
        for (auto& f : render_features::List())
            if (f.name == n) order.push_back(&f);
    for (auto& f : render_features::List())
        if (std::find(order.begin(), order.end(), &f) == order.end()) order.push_back(&f);
    for (auto* fp : order) {
        auto& f = *fp;
        if (!f.name.compare(0, 9, "Visualize") || !f.name.compare(0, 8, "Readback") || f.name == "LightingOnly" ||
            f.name == "EncodeBaseColor")
            continue;
        const int id = f.id;
        o.AddBool("Effects", "", f.name.c_str(), &f.toggled,
                  "Switches this rendering feature of the game on / off live (the game's own debug switch). Checked = "
                  "changed from the game's normal state. Not saved: everything is normal again at the next start.",
                  [id] { render_features::Request(id); });
    }
    o.AddAction("Effects", "Undo all effect changes", [] {
        for (auto& f : render_features::List())
            if (f.toggled) f.toggled = false, render_features::Request(f.id);
    }, "Switches every feature changed on this page back.");
    o.AddBool("Game", "VerboseLog", "Verbose log", &c.verboseLog, "More detail in cdvr.log.");
    o.AddAction("Game", "Debug: capture 4 frames (in 5 s)", [] { xr::RequestShotBurst(5000); },
                "Saves the next 4 frames sent to the headset as xrshot_N.bmp in the game folder, 5 seconds after you "
                "press it: close the menu and hold still. For bug reports.");
}

}  // namespace

bool Init(ID3D12Device* dev, int framesInFlight) {
    vrkit::SetLog(&LogToMod);
    g_place.distance = vr::g_config.menuDistance;
    g_place.width = vr::g_config.menuWidth;
    g_place.offsetY = vr::g_config.menuOffsetY;
    g_place.anchor = vr::g_config.menuAnchor;
    Register();
    vrkit::menu::Settings s;
    s.title = "Crimson Desert VR " CDVR_VERSION;
    s.configPath = vr::g_gameDir + L"\\cdvr_config.txt";
    s.statusLine = [] {
        char b[320];
        snprintf(b, sizeof(b), "%s   %u fps   %s   HUD %s   head aim %s", ModeName(vr::g_config.vrMode), xr::VrFramesPerSecond(),
                 render_size::Status(), vr::g_config.hudLayer ? "panel" : "in view", aim::Status());
        return std::string(b);
    };
    return vrkit::menu12::Init(dev, framesInFlight, s);
}

const vrkit::menu::Placement& Placement() { return g_place; }

}  // namespace menu_options
