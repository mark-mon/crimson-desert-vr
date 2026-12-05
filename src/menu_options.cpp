#include "menu_options.h"
#include "compat.h"
#include "fp_presets.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "aim.h"
#include "config.h"
#include "fp.h"
#include "hotkeys.h"
#include "log.h"
#include "lod_bias.h"
#include "rawinput_hook.h"
#include "render_features.h"
#include "render_size.h"
#include "shot.h"
#include "sl_hooks.h"
#include "stereo_render.h"
#include "version.h"
#include "vrkit_menu_core.h"
#include "vrkit_menu_d3d12.h"
#include "vrkit_options.h"
#include "vrs.h"
#include "xr_screen.h"

// CDVR 1.1 VR panel: the options of cdvr_config.txt on tabs, organised like the GOTGVR panel (View, Camera, HUD,
// Graphics, Screen, Advanced, Effects, Hotkeys), each tab in sections. Changes apply live where the mod can; the config
// file is written when the panel closes.
namespace menu_options {

namespace {
// Panel dump (Advanced page): a text file with every option, then vrkit walks the pages and xr_screen saves the images.
void DumpPanel() {
    if (vrkit::menu::core::DumpActive()) return;
    const std::wstring dir = shot::NewFolder(L"panel_dump");
    auto& opts = vrkit::Options::Get();
    std::string out;
    char line[256];
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(line, sizeof line, "# CDVR %s panel settings (%04u-%02u-%02u %02u:%02u)\n\n", CDVR_VERSION, t.wYear, t.wMonth, t.wDay,
             t.wHour, t.wMinute);
    out += line;
    out += "Value = as shown in the panel; [Key = value] = the line in cdvr_config.txt (no key: an action, not saved).\n";
    int pageNo = 0;
    for (const std::string& pg : opts.Pages()) {
        snprintf(line, sizeof line, "\n## %02d %s\n", ++pageNo, pg.c_str());
        out += line;
        std::string group = "\x01";
        for (const vrkit::Option& op : opts.All()) {
            if (op.page != pg || (op.visible && !op.visible())) continue;   // as the panel shows it now
            if (op.group != group) {
                group = op.group;
                if (!group.empty()) out += "\n### " + group + "\n";
            }
            out += "\n- " + op.label;
            if (op.type != vrkit::OptType::Action) out += ": " + opts.DisplayText(op);
            if (!op.key.empty()) {
                out += "  [" + op.key + " = " + opts.ValueText(op) + "]";
                if (!op.defaultText.empty() && op.defaultText != opts.ValueText(op)) out += "  (default " + op.defaultText + ")";
            }
            if (op.needsRestart) out += "  (restart)";
            out += "\n";
            if (!op.help.empty()) out += "  " + op.help + "\n";
        }
    }
    const std::wstring path = dir + L"\\settings.md";
    if (FILE* f = _wfopen(path.c_str(), L"wb")) {
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
    }
    LOG("Panel dump: %zu options written to %ls; page images follow", opts.All().size(), path.c_str());
    vrkit::menu::core::StartDump();
}
}  // namespace
namespace {

vrkit::menu::Placement g_place;  // where the menu panel appears (World / Head anchor)
std::string g_vrMode;            // "Flat" / "Mono" / "Native" / "Recon", mirrors g_config.vrMode

// 1.3.5: stereo reconstruction removed from the release (a saved "Recon" opens as Native)
// 1.4: Fast Stereo Reconstruction = VRMode 3 ("Fast")
const char* ModeName(int m) { return m == 3 ? "Fast" : m == 4 || m == 2 ? "Native" : m == 1 ? "Mono" : "Flat"; }
int ModeOf(const std::string& s) { return s == "Fast" ? 3 : s == "Recon" || s == "Native" ? 2 : s == "Mono" ? 1 : 0; }

void ApplyMode() {
    const int m = ModeOf(g_vrMode);
    vr::g_config.vrMode = m;
    stereo_render::SetStereoMode(m);
    LOG("Menu: VRMode -> %s", ModeName(m));
}

void LogToMod(const char* m) { LOG("%s", m); }
bool Recon() { return false; }

// every offset slider moves by OffsetStepCm per press
void OffsetStepApply() {
    const float st = vr::g_config.offsetStepCm * 0.01f;
    for (auto& op : vrkit::Options::Get().All())
        if (op.key == "CameraOffsetX" || op.key == "CameraOffsetY" || op.key == "CameraOffsetZ" || op.key == "FpOffsetX" ||
            op.key == "FpOffsetY" || op.key == "FpEyeForward")
            op.step = op.key.compare(0, 2, "Fp") == 0 ? (std::max)(0.01f, st * 0.2f) : st;
}

void Register() {
    using vrkit::Options;
    Options& o = Options::Get();
    if (!o.All().empty()) return;
    auto& c = vr::g_config;
    g_vrMode = ModeName(c.vrMode);
    auto grp = [](vrkit::Option& op, const char* g) -> vrkit::Option& { op.group = g; return op; };

    // =================================================================== View
    {
        auto& mode = o.AddChoice("View", "VRMode", "VR mode", &g_vrMode, {"Native", "Fast", "Mono", "Flat"},
                                 "Native: each eye rendered by the game from its own camera, the game clock held for the right eye "
                                 "(two game frames per VR frame) - every pixel exact. Fast Stereo Reconstruction: one eye drawn per "
                                 "game frame, the other rebuilt from its picture and depth (and its own last frame where the drawn eye "
                                 "cannot see) - about twice Native's frame rate; reflections, fog and particles can show slight depth "
                                 "errors. Needs DLSS or FSR on. Mono: head-tracked, the same image in both eyes. Flat: the game on a "
                                 "screen. F8 cycles them.",
                                 [] { ApplyMode(); });
        mode.choiceLabels = {"Native stereo (2 views)", "Fast Stereo Reconstruction", "Mono (head-tracked)", "Flat screen"};
        mode.group = "Stereo";
        grp(o.AddFloat("View", "WorldScale", "World scale", &c.worldScale, 0.1f, 10.f, 0.05f, 2,
                       "Metres of game world per metre of head movement and eye distance. Bigger = you feel smaller."), "Stereo");
        grp(o.AddBool("View", "PositionTracking", "Head position tracking", &c.positionTracking,
                      "Off: only head rotation moves the camera (the eye distance stays)."), "Stereo");
        grp(o.AddFloat("View", "FovScale", "Field of view scale", &c.fovScale, 0.5f, 1.5f, 0.05f, 2,
                       "Render a wider (or narrower) view than the headset's."), "Stereo");
        grp(o.AddBool("View", "AsymmetricEyes", "Headset-shaped eyes (Native)", &c.asymmetricEyes,
                      "Native draws each eye with the headset's own off-centre field of view - wider on the outer side than on the "
                      "nose side - so the render is the headset's size (about a quarter fewer pixels than a centred view as wide as "
                      "the outer side). Off: centred views as in 1.3.0."), "Stereo");

        auto rec = [] { return Recon(); };
        auto& rp = o.AddFloat("View", "ReconParallax", "Depth strength", &c.reconParallax, 0.f, 2.f, 0.05f, 2,
                              "How far apart the two rebuilt eyes are (x your own eye distance). Lower it if close things look doubled, "
                              "raise it for more depth. 1 = your own eye distance.");
        rp.group = "Reconstruction"; rp.visible = rec;
        auto& rn = o.AddFloat("View", "ReconNearLimit", "Close-object limit (m)", &c.reconNearLimit, 0.f, 2.f, 0.05f, 2,
                              "Things closer than this come out of the screen more gently: their depth keeps growing, but slower. Very "
                              "close things (a wall, your horse's head, a character next to the camera) otherwise open gaps too wide "
                              "to fill cleanly and are hard on the eyes. Nothing farther changes. 0 = off.");
        rn.group = "Reconstruction"; rn.visible = rec;
        auto& rb = o.AddFloat("View", "ReconBlend", "Infill blend", &c.reconBlend, 0.f, 3.f, 0.1f, 1,
                              "The blend band across the edge of the filled gaps (beside close objects): 0 = hard edge, 2 = default, "
                              "3 = widest. The fill itself is always a copy of the real background next to the gap, never the object.");
        rb.group = "Reconstruction"; rb.visible = rec;
        auto& rd = o.AddFloat("View", "ReconDetail", "Infill detail", &c.reconDetail, 0.f, 1.f, 0.05f, 2,
                              "How much of the copied background's fine detail the blend band keeps (0.5 default).");
        rd.group = "Reconstruction"; rd.visible = rec;
        auto& rc = o.AddFloat("View", "ReconEyeCover", "Outer edge drawn", &c.reconEyeCover, 0.f, 1.f, 0.05f, 2,
                              "How much of each eye's outer edge the game draws (the rest repeats the picture's rim). 0 = one eye "
                              "wide (fastest), 0.5 = default (~1.15 x an eye), 1 = both eyes' full width (slowest). Needs a "
                              "moment to resize.");
        rc.group = "Reconstruction"; rc.visible = rec;

        grp(o.AddFloat("View", "RenderScale", "VR resolution", &c.renderScale, 0.f, 2.f, 0.05f, 2,
                       "Per-eye resolution relative to the headset's recommended size (1.00 = 100 %). Lower = faster, higher = "
                       "sharper. 0 = the game's own resolution. Applied within a second."), "VR resolution");
        grp(o.AddButtons("View", "Resolution", [] { return std::string(render_size::Status()); }, {"HEADSET DEFAULT"},
                         {[] {
                             for (auto& op : vrkit::Options::Get().All())
                                 if (op.key == "RenderScale") { vrkit::Options::Get().SetNumber(op, 1.f); break; }
                         }},
                         "The resolution the game renders each eye at now. HEADSET DEFAULT: back to the headset's recommended size (x1.00)."),
            "VR resolution");

        // 1.3.7: the 1.3.5 frame limiter is removed (it waited between the two eye frames of a stereo pair: broken stereo)
        grp(o.AddBool("View", "FoveatedDlss", "Foveated DLSS", &c.foveatedDlss,
                      "DLSS only on the centre of each eye; the edges get the game's render image (smoothed by a light TAA). Big "
                      "performance gain, the centre stays as sharp. Needs DLSS on in the game.",
                      [] { vr::ApplyFoveatedDlss(); }), "Performance");
        grp(o.AddBool("View", "FoveatedRendering", "Foveated rendering", &c.foveatedRendering,
                      "Shades the edges of each eye image at a lower rate (variable rate shading): faster, the centre stays sharp."),
            "Performance");

        grp(o.AddAction("View", "Recenter view (F9)", [] { xr::RequestRecenter(); },
                        "Makes your current head position the centre and puts the screen and the HUD in front of you."), "Quick actions");
        grp(o.AddAction("View", "First person on / off (End)", [] { fp::Set(!vr::g_config.firstPerson, "panel"); },
                        "The camera in the character's head / back behind the shoulder. Settings: Camera tab. The zoom is sent when "
                        "this panel closes."), "Quick actions");
        grp(o.AddAction("View", "Flat screen on / off (F6)", [] {
                static int s_prev = 4;
                if (vr::g_config.vrMode != 0) { s_prev = vr::g_config.vrMode; SetVrMode(0); } else SetVrMode(s_prev ? s_prev : 4);
            }, "The flat virtual screen until pressed again."), "Quick actions");
        grp(o.AddAction("View", "Screenshot (Delete)", [] { shot::Request(); },
                        "Saves the headset image as a PNG in CDVR\\screenshots next to the game."), "Quick actions");
    }

    // =================================================================== Camera
    {
        grp(o.AddBool("Camera", "HeadAim", "Head aim", &c.headAim,
                      "The game camera follows your head, so the bow, interaction and the crosshair go where you look. Off: the "
                      "bow aims with the mouse / right stick as usual."), "Aiming");
        static std::string s_trig;
        s_trig = c.headAimTrigger == 1 ? "Key" : c.headAimTrigger == 3 ? "Always" : "Crosshair";
        auto& ht = o.AddChoice("Camera", "HeadAimTrigger", "Head aim: HUD locks to the view", &s_trig, {"Crosshair", "Key", "Always"},
                               "When the HUD centres on your view so its crosshair / markers sit on the aim line. Bow crosshair shown: "
                               "whenever the bow's crosshair (or the LB search marker) is on screen. Q / LT: while LT is held, or Q "
                               "toggles it. Always: all the time.",
                               [] { vr::g_config.headAimTrigger = s_trig == "Key" ? 1 : s_trig == "Always" ? 3 : 0; });
        ht.choiceLabels = {"Bow crosshair shown", "Q / LT (bow aim button)", "Always"};
        ht.group = "Aiming";
        grp(o.AddBool("Camera", "DecoupledPitch", "Decoupled pitch", &c.decoupledPitch,
                      "The mouse / right stick no longer tilt the VR view up and down - your head does (no forced pitch, much more "
                      "comfortable). Left / right turning stays on the mouse / stick. With Head aim on, aiming follows your head's "
                      "pitch. Cutscene cameras keep their own pitch."), "Aiming");
        grp(o.AddBool("Camera", "HeadAimFirstPerson", "Head steering in first person", &c.headAimFirstPerson,
                      "First person: the character turns to where you look - sword swings, spells, the bow, interaction and the "
                      "walking direction follow your head (yaw and pitch). Your mouse / right stick still turn the camera as "
                      "usual; steering pauses while you use them. Needs Head aim on."), "Head steering");
        grp(o.AddBool("Camera", "HeadAimCombat", "Head steering in combat", &c.headAimCombat,
                      "First or third person: after an attack input (left / right mouse button, RB / RT / X / Y / B / LB on the "
                      "pad) the character turns to where you look, so you direct the weapon with your head. Ends a few seconds "
                      "after the last attack. Needs Head aim on."), "Head steering");
        grp(o.AddFloat("Camera", "HeadAimCombatHold", "Combat steering: hold (s)", &c.headAimCombatHold, 0.5f, 30.f, 0.5f, 1,
                       "How long combat steering stays on after the last attack input."), "Head steering");
        grp(o.AddBool("Camera", "HeadAimCombatPitch", "Combat steering: also up / down", &c.headAimCombatPitch,
                      "Combat steering follows the head's pitch too (off: turns left / right only, the camera height stays yours)."),
            "Head steering");
        static std::string s_dev;
        s_dev = c.headAimDevice == 1 ? "Pad" : c.headAimDevice == 2 ? "Mouse" : "Auto";
        auto& hd = o.AddChoice("Camera", "HeadAimDevice", "Steering input", &s_dev, {"Auto", "Pad", "Mouse"},
                               "How the mod turns the game camera: Auto uses the device you played with last (pad within 10 s, else "
                               "the mouse). Pad: right-stick input. Mouse: relative mouse motion (its sensitivity is learned).",
                               [] { vr::g_config.headAimDevice = s_dev == "Pad" ? 1 : s_dev == "Mouse" ? 2 : 0; });
        hd.choiceLabels = {"Auto (last used)", "Pad right stick", "Mouse"};
        hd.group = "Head steering";
        grp(o.AddFloat("Camera", "HeadAimSteerRate", "Steering speed", &c.headAimSteerRate, 0.05f, 0.9f, 0.05f, 2,
                       "How much of the head-to-camera difference is corrected each frame with the mouse (higher = snappier, too "
                       "high can wobble)."), "Head steering");

        // ---- first person
        grp(o.AddBool("Camera", "FirstPerson", "First person (End)", &c.firstPerson,
                      "Your view out of the character's eyes - every character, on foot, in combat, aiming, parrying, riding, "
                      "gliding, swimming, climbing. Built into the mod: nothing to install. The game's camera presets get a "
                      "first-person zoom level on the face as the game loads them; this switch zooms the camera to it (one "
                      "wheel step every 30 ms, sent when the panel closes) and back out. Only this switch or End turns it on; every start is third person. "
                      "Cutscenes keep their own cameras.",
                      [] { fp::Set(vr::g_config.firstPerson, "panel"); }), "First person");
        grp(o.AddButtons("Camera", "First person (built in)", [] { return std::string(fppresets::Status()); }, {"ZOOM IN AGAIN"},
                         {[] { fp::Reassert(); }},
                         "Whether the game's camera presets were given their first-person zoom level this session (they are read "
                         "once, when the game loads)."), "First person");
        {
            auto& bi = o.AddBool("Camera", "FpBuiltIn", "Built-in first-person presets", &c.fpBuiltIn,
                                 "Off: the game's presets are left alone (for a first-person preset mod of your own). Takes effect at "
                                 "the next start.");
            bi.needsRestart = true;
            bi.group = "First person";
            static std::string s_bone;
            s_bone = c.fpBone == 1 ? "Head" : "Face";
            auto& bo = o.AddChoice("Camera", "FpBone", "Eye position", &s_bone, {"Face", "Head"},
                                   "Face: the face bone, at the eyes (TrueFirstPerson). Head: the head bone (Realistic First-Person). "
                                   "Next start.",
                                   [] { vr::g_config.fpBone = s_bone == "Head" ? 1 : 0; });
            bo.choiceLabels = {"Face (eyes)", "Head bone"};
            bo.needsRestart = true;
            bo.group = "First person";
            auto& hh = o.AddBool("Camera", "FpHideHead", "Hide own head", &c.fpHideHead,
                                 "Cuts the character's head mesh in front of the camera (no hair, hood or helmet in view). Next start.");
            hh.needsRestart = true;
            hh.group = "First person";
        }
        grp(o.AddFloat("Camera", "FpOffsetX", "Eye X (right)", &c.fpOffsetX, -1.f, 1.f, 0.01f, 2,
                       "Metres from the head camera, along the camera's right axis. First person only."), "First person");
        grp(o.AddFloat("Camera", "FpOffsetY", "Eye Y (up)", &c.fpOffsetY, -1.f, 1.f, 0.01f, 2,
                       "Metres up from the head camera. Raise it if you see the inside of the head or the eyes sit too low."), "First person");
        grp(o.AddFloat("Camera", "FpEyeForward", "Eye Z (forward)", &c.fpOffsetZ, -1.f, 1.f, 0.01f, 2,
                       "Metres forward from the head camera (default 0.35; 0.05 - 0.10 = just in front of the face)."), "First person");
        grp(o.AddFloat("Camera", "FpBobFilter", "Head bob filter", &c.fpBobFilter, 0.f, 1.f, 0.05f, 2,
                       "Smooths the up-and-down bob the head bone makes when walking, running and fighting (only the fast part: "
                       "jumps, stairs and climbing still move you at once, never more than 6 cm behind). 0 = off."), "First person");
        grp(o.AddBool("Camera", "FpSuspendCutscenes", "Cutscenes keep their camera", &c.fpSuspendCutscenes,
                      "Cutscene and scripted cameras are shown as the game films them; first person comes back (zoomed in again) "
                      "when the gameplay camera returns."), "First person");
        grp(o.AddInt("Camera", "FpZoomNotches", "Zoom steps in", &c.fpZoomNotches, -30, 30, 1,
                     "Mouse-wheel steps sent to zoom the game camera fully in (the head camera is the closest zoom level). Negative "
                     "if your wheel zooms the other way."), "First person");
        grp(o.AddInt("Camera", "FpZoomOutNotches", "Zoom steps back out", &c.fpZoomOutNotches, 0, 30, 1,
                     "Steps back out to a third-person distance when first person is switched off."), "First person");
        grp(o.AddAction("Camera", "Zoom in again", [] { fp::Reassert(); },
                        "Sends the zoom-in again, if the game zoomed the camera back out."), "First person");
        grp(o.AddAction("Camera", "Reset first person", [] {
                vr::g_config.fpOffsetX = vr::g_config.fpOffsetY = 0.f; vr::g_config.fpOffsetZ = 0.35f;
                vr::g_config.fpBobFilter = 0.5f;
            }, "Eye offsets 0, bob filter 0.50."), "First person");

        // ---- third person
        grp(o.AddFloat("Camera", "OffsetStepCm", "Offset step (cm per press)", &c.offsetStepCm, 1.f, 50.f, 1.f, 0,
                       "How far one press moves the camera offsets below (first-person eye offsets: a fifth of it).",
                       [] { OffsetStepApply(); }), "Third-person camera");
        grp(o.AddFloat("Camera", "CameraOffsetX", "Camera X (right)", &c.camOffsetX, -5.f, 5.f, 0.05f, 2,
                       "Metres along the game camera's right axis (moves the shoulder view sideways)."), "Third-person camera");
        grp(o.AddFloat("Camera", "CameraOffsetY", "Camera Y (up)", &c.camOffsetY, -5.f, 5.f, 0.05f, 2,
                       "Metres up (a higher or lower view over the character)."), "Third-person camera");
        grp(o.AddFloat("Camera", "CameraOffsetZ", "Camera Z (forward)", &c.camOffsetZ, -10.f, 10.f, 0.05f, 2,
                       "Metres forward: the game camera sits behind the character, forward brings you closer, negative farther "
                       "out for a wide view of the battle."), "Third-person camera");
        grp(o.AddAction("Camera", "Reset camera offsets", [] { vr::g_config.camOffsetX = vr::g_config.camOffsetY = vr::g_config.camOffsetZ = 0.f; },
                        "Third-person offsets back to 0."), "Third-person camera");

        // ---- cutscenes and culling
        grp(o.AddBool("Camera", "RemoveLetterbox", "Cutscenes without black bars", &c.removeLetterbox,
                      "The black bars at the top and bottom of cinematics are removed and the scene fills your whole view."), "Cutscenes");
        grp(o.AddBool("Camera", "CutsceneHeadAtSource", "Cutscene camera: head at the source", &c.scriptedAtSource,
                      "Cinematics use their own cameras. On: your head pose and eye separation are written into those cameras "
                      "themselves, so everything the game draws from them follows."), "Cutscenes");
        grp(o.AddBool("Camera", "ScriptedEyeFix", "Cutscene stereo fix", &c.scriptedEyeFix,
                      "Cinematics: the eye separation also applies everywhere the game reads that camera's position (ground and "
                      "terrain)."), "Cutscenes");
        static std::string s_cull;
        s_cull = c.cullingFov == 0.f ? "Game" : "Headset";
        auto& cull = o.AddChoice("Camera", "NpcCulling", "Characters at the edge of view", &s_cull, {"Headset", "Game"},
                                 "Headset: characters (NPCs, animals) stay drawn across your whole headset view. Game: the game's own "
                                 "narrower camera decides (they can vanish near the edge of your view).",
                                 [] { vr::g_config.cullingFov = s_cull == "Game" ? 0.f : -1.f; });
        cull.choiceLabels = {"Kept across the headset view", "Game's camera (narrower)"};
        cull.group = "Cutscenes";
    }

    // =================================================================== HUD
    {
        grp(o.AddBool("HUD", "HudLayer", "HUD on its own panel", &c.hudLayer,
                      "The game's HUD (and its menus) float on a panel in front of you instead of being painted into the 3D view."), "HUD panel");
        static std::string s_hudAnchor;
        s_hudAnchor = c.hudAnchor ? "World" : "Head";
        auto& ha = o.AddChoice("HUD", "HudAnchor", "HUD anchor", &s_hudAnchor, {"Head", "World"},
                               "Head: the HUD panel follows your view. World: it stays in place in the room, in front of where you "
                               "faced at the last recenter.",
                               [] { vr::g_config.hudAnchor = s_hudAnchor == "World" ? 1 : 0; });
        ha.choiceLabels = {"Follows head", "Fixed in room"};
        ha.group = "HUD panel";
        grp(o.AddFloat("HUD", "HudDistance", "HUD distance (m)", &c.hudDistance, 0.3f, 10.f, 0.1f, 1, "How far away the HUD panel floats."), "HUD panel");
        grp(o.AddFloat("HUD", "HudWidth", "HUD width (m)", &c.hudWidth, 0.2f, 10.f, 0.05f, 2, "Width of the HUD panel."), "HUD panel");
        grp(o.AddFloat("HUD", "HudHeight", "HUD height offset (m)", &c.hudHeight, -3.f, 3.f, 0.05f, 2, "Moves the HUD panel up or down."), "HUD panel");
        grp(o.AddAction("HUD", "HUD panel on / off (F7)", [] { xr::SetHudHidden(!xr::HudHidden()); },
                        "Hides / shows the HUD panel (screenshots, a clean view)."), "HUD panel");
        grp(o.AddFloat("HUD", "HudAimDistance", "HUD distance while aiming (m)", &c.hudAimDistance, 0.3f, 100.f, 0.5f, 1,
                       "While aiming a bow with head aim, the HUD follows your view, centred on the aim, at this distance - far away "
                       "so the crosshair is not seen double at distant targets."), "While aiming");
        grp(o.AddFloat("HUD", "HudAimSize", "HUD size while aiming", &c.hudAimSize, 0.2f, 5.f, 0.05f, 2,
                       "Size of the HUD while aiming, relative to its normal apparent size."), "While aiming");
    }

    // =================================================================== Graphics
    {
        static std::string s_preset;
        s_preset = c.dlssPreset == 10 ? "J" : c.dlssPreset == 11 ? "K" : c.dlssPreset == 12 ? "L" : c.dlssPreset == 13 ? "M" : "Default";
        auto& dp = o.AddChoice("Graphics", "DlssPreset", "DLSS model", &s_preset, {"Default", "J", "K", "L", "M"},
                               "DLSS model (preset). Default = the driver's / game's choice. J / K: transformer model (DLSS 4). L / M: "
                               "DLSS 4.5 models. Applied immediately.",
                               [] {
                                   const std::string& p = s_preset;
                                   vr::g_config.dlssPreset = p == "J" ? 10 : p == "K" ? 11 : p == "L" ? 12 : p == "M" ? 13 : 0;
                                   sl_hooks::ReapplyDlssOptions();
                               });
        dp.choiceLabels = {"Default", "J (transformer)", "K (transformer)", "L (DLSS 4.5)", "M (DLSS 4.5)"};
        dp.group = "DLSS";
        static std::string s_mv;
        s_mv = c.motionRebuild >= 4 ? "Wind" : c.motionRebuild == 3 ? "Full" : c.motionRebuild == 2 ? "Basic" : "Off";
        auto& mvc = o.AddChoice("Graphics", "MotionRebuild", "Stereo motion vector fix", &s_mv, {"Wind", "Full", "Basic", "Off"},
                                "Native stereo: the game's motion vectors point to the other eye; the fix rebuilds them per eye so DLSS "
                                "blends each eye with its own previous frame (sharper, less ghosting). Not used by reconstruction.",
                                [] { vr::g_config.motionRebuild = s_mv == "Wind" ? 4 : s_mv == "Full" ? 3 : s_mv == "Basic" ? 2 : 0; });
        mvc.choiceLabels = {"Full + wind (test)", "Full (recommended)", "Basic", "Off (game vectors)"};
        mvc.group = "DLSS";
        grp(o.AddFloat("Graphics", "LumaSharpen", "Sharpening", &c.lumaSharpen, 0.f, 3.f, 0.05f, 2,
                       "Sharpens the image sent to the headset (luma only, like ReShade's LumaSharpen). 0 = off; 0.3 - 0.8 is a "
                       "good range, a little more with stereo reconstruction or DLSS Performance."), "DLSS");
        grp(o.AddFloat("Graphics", "FoveatedDlssSize", "Foveated DLSS: centre size", &c.foveatedDlssSize, 0.2f, 1.f, 0.05f, 2,
                       "Size of the DLSS centre as a fraction of the eye image (0.60 = 60 % wide and high).",
                       [] { vr::ApplyFoveatedDlss(); }), "Foveation");
        grp(o.AddBool("Graphics", "FoveatedDlssTaa", "Foveated DLSS: smooth the edges", &c.foveatedDlssTaa,
                      "On: the edges are stabilised with a light TAA (less shimmer). Off: plain upscale (cheaper).",
                      [] { vr::ApplyFoveatedDlss(); }), "Foveation");
        grp(o.AddFloat("Graphics", "FoveatedInner", "Foveated: full-detail radius", &c.foveatedInner, 0.05f, 2.f, 0.05f, 2,
                       "Radius of the full-detail centre, as a fraction of the half height of the eye image."), "Foveation");
        grp(o.AddFloat("Graphics", "FoveatedMiddle", "Foveated: half-rate radius", &c.foveatedMiddle, 0.05f, 3.f, 0.05f, 2,
                       "Out to this radius shading is at half rate (2x2); beyond it the outer rate below."), "Foveation");
        static std::string s_outer;
        s_outer = c.foveatedOuterRate ? "4x4" : "2x2";
        auto& orate = o.AddChoice("Graphics", "FoveatedOuterRate", "Foveated: outer rate", &s_outer, {"2x2", "4x4"},
                                  "Shading rate at the edges: 2x2 (one shade per 4 pixels) or 4x4 (one per 16, fastest).",
                                  [] { vr::g_config.foveatedOuterRate = s_outer == "4x4" ? 1 : 0; });
        orate.choiceLabels = {"2x2 (softer)", "4x4 (fastest)"};
        orate.group = "Foveation";
    }

    // =================================================================== Screen
    {
        grp(o.AddFloat("Screen", "ScreenDistance", "Screen distance (m)", &c.screenDistance, 0.5f, 20.f, 0.1f, 1,
                       "How far away the virtual screen is (applied at once).", [] { xr::RequestRecenter(); }), "Virtual screen");
        grp(o.AddFloat("Screen", "ScreenWidth", "Screen width (m)", &c.screenWidth, 0.5f, 30.f, 0.1f, 1, "Width of the virtual screen."), "Virtual screen");
        grp(o.AddFloat("Screen", "ScreenVerticalOffset", "Screen height offset (m)", &c.screenVerticalOffset, -3.f, 3.f, 0.05f, 2,
                       "Moves the screen up or down.", [] { xr::RequestRecenter(); }), "Virtual screen");
        grp(o.AddBool("Screen", "ScriptedOnScreen", "Scripted scenes on the screen", &c.scriptedOnScreen,
                      "Scenes the game films with its own scripted camera are shown on the theater screen, fixed in the room, "
                      "instead of around you."), "Virtual screen");
        const size_t before = o.All().size();
        vrkit::menu::AddPlacementOptions(o, g_place, "Screen");
        for (size_t k = before; k < o.All().size(); ++k) o.All()[k].group = "VR panel";
        grp(o.AddFloat("Screen", "MenuOpacity", "Panel opacity", &c.menuOpacity, 0.3f, 1.f, 0.05f, 2,
                       "How much of the game shows through this panel's black glass (1 = solid).",
                       [] { vrkit::menu::core::SetBackgroundAlpha(vr::g_config.menuOpacity); }), "VR panel");
        static std::string s_shot;
        s_shot = c.screenshotView ? "Both" : "Left";
        auto& sv = o.AddChoice("Screen", "ScreenshotView", "Screenshot (Delete)", &s_shot, {"Left", "Both"},
                               "Delete saves a PNG in CDVR\\screenshots next to the game. Left: the left eye as the headset shows it. "
                               "Both: the two eyes side by side (stereo modes).",
                               [] { vr::g_config.screenshotView = s_shot == "Both" ? 1 : 0; });
        sv.choiceLabels = {"Left eye", "Both eyes side by side"};
        sv.group = "Screenshots";
        grp(o.AddAction("Screen", "Take a screenshot now", [] { shot::Request(); }, "Saves the next VR frame (closes nothing)."), "Screenshots");
    }

    // =================================================================== Advanced
    {
        // 1.3.5: stereo reconstruction removed from the release (its settings are no longer shown)
        auto& lb = o.AddFloat("Advanced", "TextureLodBias", "Texture sharpness (LOD bias)", &c.textureLodBias, -3.f, 1.f, 0.25f, 2,
                              "Extra mip bias on the game's textures (negative = sharper; too low shimmers). Takes effect at the next start.");
        lb.needsRestart = true;
        lb.group = "Image";
        grp(o.AddBool("Advanced", "VerboseLog", "Verbose log", &c.verboseLog, "More detail in cdvr.log."), "Diagnostics");
        {
            grp(o.AddButtons("Advanced", "Game version check", [] { return std::string(compat::Summary()); }, {"WRITE LIST TO LOG"},
                             {[] { LOG("compat: %s\n%s", compat::Summary(), compat::Details()); }},
                             "Every engine hook is found by its code signature when the game starts (no fixed addresses), with looser "
                             "fallback signatures and data-layout checks for game updates; a hook that is not found switches only its "
                             "own feature off."), "Diagnostics");
        }
        grp(o.AddAction("Advanced", "Dump all panel pages (images + settings)", [] { DumpPanel(); },
                        "Saves a PNG of every page of this panel (long pages in several parts) and a text file with every "
                        "setting, its config key, current value, default and help text, in <game>\\CDVR\\panel_dump_<date>. "
                        "Takes a few seconds; the panel walks through the pages by itself."), "Diagnostics");
        grp(o.AddAction("Advanced", "Debug: capture 4 frames (in 5 s)", [] { xr::RequestShotBurst(5000); },
                        "Saves the next 4 frames sent to the headset as xrshot_N.bmp in the game folder, 5 seconds after you press "
                        "it: close the panel and hold still. For bug reports."), "Diagnostics");
    }

    // =================================================================== Effects (the game's own rendering switches)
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
    for (auto* fptr : order) {
        auto& f = *fptr;
        if (!f.name.compare(0, 9, "Visualize") || !f.name.compare(0, 8, "Readback") || f.name == "LightingOnly" ||
            f.name == "EncodeBaseColor")
            continue;
        const int id = f.id;
        o.AddBool("Effects", "", f.name.c_str(), &f.toggled,
                  "Switches this rendering feature of the game on / off live (the game's own debug switch). On = changed from the "
                  "game's normal state. Not saved: everything is normal again at the next start. Turning expensive effects off "
                  "(global illumination, participating media, HBAO) buys fps.",
                  [id] { render_features::Request(id); }).group = "Game rendering features";
    }
    o.AddAction("Effects", "Undo all effect changes", [] {
        for (auto& f : render_features::List())
            if (f.toggled) f.toggled = false, render_features::Request(f.id);
    }, "Switches every feature changed on this page back.").group = "Game rendering features";

    // =================================================================== Hotkeys
    hotkeys::Register(o);
    OffsetStepApply();
}

}  // namespace

void SetVrMode(int m) {
    if (m == 4) m = 2;   // the old reconstruction
    g_vrMode = ModeName(m);
    ApplyMode();
}

bool Init(ID3D12Device* dev, int framesInFlight) {
    vrkit::SetLog(&LogToMod);
    g_place.distance = vr::g_config.menuDistance;
    g_place.width = vr::g_config.menuWidth;
    g_place.offsetY = vr::g_config.menuOffsetY;
    g_place.anchor = vr::g_config.menuAnchor;
    Register();
    vrkit::menu::Settings s;
    s.title = "Crimson Desert VR " CDVR_VERSION;
    s.texW = 1280;
    s.texH = 900;
    s.fontPx = 26.f;
    s.backgroundAlpha = vr::g_config.menuOpacity;
    s.configPath = vr::g_gameDir + L"\\cdvr_config.txt";
    s.statusLine = [] {
        char b[320];
        const int m = vr::g_config.vrMode;
        const char* mode = m == 4 ? (stereo_render::ReconActive() ? "RECON 3D" : "RECON (MENU)") : m == 3 ? (stereo_render::WarpActive() ? "FAST 3D" : "FAST (MENU)") : m == 2 ? "NATIVE 3D" : m == 1 ? "MONO" : "FLAT";
        snprintf(b, sizeof(b), "CDVR %s   %s   %u FPS   %s   %s   HEAD AIM %s", CDVR_VERSION, mode, xr::VrFramesPerSecond(),
                 render_size::Status(), fp::Status(), aim::Status());
        return std::string(b);
    };
    const bool ok = vrkit::menu12::Init(dev, framesInFlight, s);
    vrkit::SetChangeHook([](const char* k, const char* a, const char* b) { LOG("option %s: %s -> %s", k, a, b); });
    vrkit::Options::Get().Snapshot();
    if (ok) hotkeys::Start();
    LOG("VR panel: %s (%u x %u) - %s or the pad combination opens it", ok ? "ready" : "init FAILED", vrkit::menu12::Width(),
        vrkit::menu12::Height(), "Insert");
    return ok;
}

void PerFrame() {
    rawinput::PanelFrame(vrkit::menu::core::IsOpen());
    hotkeys::Run();
    fp::Frame();
    static ULONGLONG s_next = 0;
    if (GetTickCount64() > s_next) { s_next = GetTickCount64() + 15000; rawinput::Report(); }
    static ULONGLONG s_trig = 0;   // dev: cdvr_paneldump.trigger in the game folder = the panel dump (Advanced page)
    if (GetTickCount64() > s_trig) {
        s_trig = GetTickCount64() + 1000;
        const std::wstring tp = vr::g_gameDir + L"\\cdvr_paneldump.trigger";
        if (GetFileAttributesW(tp.c_str()) != INVALID_FILE_ATTRIBUTES) { DeleteFileW(tp.c_str()); DumpPanel(); }
    }
}

const vrkit::menu::Placement& Placement() { return g_place; }

}  // namespace menu_options
