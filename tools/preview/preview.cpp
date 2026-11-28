// Renders the vrkit panel (Crimson theme) on Linux with a tiny software rasterizer -> PPM.
#include "imgui.h"
#include "vrkit_menu_core.h"
#include "vrkit_options.h"
#include "vrkit_input.h"
#include <vector>
#include <cmath>
#include <cstdio>
#include <string>
double g_fakeTime = 1.0;
namespace vrkit { namespace input {
static Settings s_set; static Mouse s_m; uint32_t g_inject = 0;
void Configure(const Settings& s) { s_set = s; } bool InstallHooks() { return true; } void SetBlocking(bool) {}
uint32_t Poll() { uint32_t b = g_inject; g_inject = 0; return b; }
void MouseReset(float x, float y) { s_m.x = x; s_m.y = y; }
float g_mx = 900, g_my = 300; bool g_mv = true;
const Mouse& PollMouse(float, float, float) { s_m.x = g_mx; s_m.y = g_my; s_m.visible = g_mv; s_m.alpha = g_mv ? 1.f : 0.f; return s_m; }
void CaptureBegin() {} int CaptureStep(Binding&) { return 0; }
static std::string g_cur; Binding ParseBinding(const std::string& t) { g_cur = t; Binding b; b.vk = t.rfind("none", 0) == 0 ? 0 : 1; b.pad = t.find("| none") == std::string::npos ? 1 : 0; return b; }
std::string BindingText(const Binding&) { return ""; }
static std::string g_lastKey, g_lastPad;
std::string KeyText(int vk, int) { return vk ? g_cur.substr(0, g_cur.find(" |")) : "none"; }
std::string PadText(unsigned p) { return p ? g_cur.substr(g_cur.find("| ") + 2) : "none"; }
}}
using namespace vrkit;
struct Img { int w, h; std::vector<float> c; };
static void Raster(Img& im, ImDrawData* dd, const unsigned char* tex, int tw, int th) {
    for (int l = 0; l < dd->CmdListsCount; l++) {
        const ImDrawList* cl = dd->CmdLists[l];
        for (auto& cmd : cl->CmdBuffer) {
            int x0c = (int)cmd.ClipRect.x, y0c = (int)cmd.ClipRect.y, x1c = (int)cmd.ClipRect.z, y1c = (int)cmd.ClipRect.w;
            for (unsigned i = 0; i < cmd.ElemCount; i += 3) {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; k++) v[k] = &cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + i + k]];
                float minx = std::fmin(v[0]->pos.x, std::fmin(v[1]->pos.x, v[2]->pos.x)), maxx = std::fmax(v[0]->pos.x, std::fmax(v[1]->pos.x, v[2]->pos.x));
                float miny = std::fmin(v[0]->pos.y, std::fmin(v[1]->pos.y, v[2]->pos.y)), maxy = std::fmax(v[0]->pos.y, std::fmax(v[1]->pos.y, v[2]->pos.y));
                int X0 = std::max(x0c, (int)floorf(minx)), X1 = std::min(x1c - 1, (int)ceilf(maxx)), Y0 = std::max(y0c, (int)floorf(miny)), Y1 = std::min(y1c - 1, (int)ceilf(maxy));
                X0 = std::max(0, X0); Y0 = std::max(0, Y0); X1 = std::min(im.w - 1, X1); Y1 = std::min(im.h - 1, Y1);
                float ax = v[0]->pos.x, ay = v[0]->pos.y, bx = v[1]->pos.x, by = v[1]->pos.y, cx = v[2]->pos.x, cy = v[2]->pos.y;
                float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
                if (fabsf(area) < 1e-8f) continue;
                for (int y = Y0; y <= Y1; y++) for (int x = X0; x <= X1; x++) {
                    float px = x + 0.5f, py = y + 0.5f;
                    float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area;
                    float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area;
                    float w2 = 1 - w0 - w1;
                    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                    float u = w0 * v[0]->uv.x + w1 * v[1]->uv.x + w2 * v[2]->uv.x, vv = w0 * v[0]->uv.y + w1 * v[1]->uv.y + w2 * v[2]->uv.y;
                    float col[4] = {0, 0, 0, 0};
                    for (int k = 0; k < 3; k++) { ImU32 c = v[k]->col; float wk = k == 0 ? w0 : k == 1 ? w1 : w2;
                        for (int ch = 0; ch < 4; ch++) col[ch] += wk * ((c >> (8 * ch)) & 255) / 255.f; }
                    int tx = std::min(tw - 1, std::max(0, (int)(u * tw))), ty = std::min(th - 1, std::max(0, (int)(vv * th)));
                    const unsigned char* t = tex + (ty * tw + tx) * 4;
                    float a = col[3] * t[3] / 255.f;
                    float* d = &im.c[(y * im.w + x) * 3];
                    for (int ch = 0; ch < 3; ch++) d[ch] = d[ch] * (1 - a) + col[ch] * t[ch] / 255.f * a;
                }
            }
        }
    }
}
int main(int argc, char** argv) {
    auto& o = Options::Get();
    static std::string mode = "Recon", trig = "Crosshair", hudA = "World", dlss = "K", mv = "Full", outer = "2x2", cull = "Headset", shotv = "Left";
    static std::string hk[8] = {"INSERT | L3+R3", "F9 | none", "none | none", "DELETE | none", "F6 | none", "F7 | none", "END | none", "F8 | none"};
    static float ws = 1, fov = 1, par = 1, nearl = 0.35f, soft = 1, cover = 0.06f, rs = 1, fpx = 0, fpy = 0.02f, fpz = 0.06f, bob = 0.5f, step = 5, cx = 0, cyy = 0.15f, cz = -0.6f, hd = 1.5f, hw = 1.6f, hh = 0, sharp = 0.5f;
    static bool pt = true, fd = true, fr = true, ha = true, fp = true, sus = true, rl = true, src = false, sef = true, hl = true;
    static int fps = 0, zin = 8, zout = 3;
    int page = argc > 1 ? atoi(argv[1]) : 0;
    auto G = [](vrkit::Option& op, const char* g) -> vrkit::Option& { op.group = g; return op; };
    auto& m = o.AddChoice("View", "VRMode", "VR mode", &mode, {"Recon","Native","Mono","Flat"}, "Stereo reconstruction: the game draws ONE view per frame and both eyes are rebuilt from its picture and depth - full frame rate, about twice the fps of Native (needs DLSS or FSR on in the game). F8 cycles them.");
    m.choiceLabels = {"Stereo reconstruction (full rate)","Native stereo (2 views)","Mono (head-tracked)","Flat screen"}; m.group = "Stereo";
    G(o.AddFloat("View", "WorldScale", "World scale", &ws, 0.1f, 10.f, 0.05f, 2, ""), "Stereo");
    G(o.AddBool("View", "PositionTracking", "Head position tracking", &pt, ""), "Stereo");
    G(o.AddFloat("View", "FovScale", "Field of view scale", &fov, 0.5f, 1.5f, 0.05f, 2, ""), "Stereo");
    G(o.AddFloat("View", "ReconParallax", "Depth strength", &par, 0, 2, 0.05f, 2, ""), "Reconstruction");
    G(o.AddFloat("View", "ReconNearLimit", "Close-object limit (m)", &nearl, 0, 2, 0.05f, 2, ""), "Reconstruction");
    G(o.AddFloat("View", "ReconInfillBlend", "Infill softness", &soft, 0, 2, 0.05f, 2, ""), "Reconstruction");
    G(o.AddFloat("View", "ReconCover", "Drawn margin", &cover, 0, 0.3f, 0.01f, 2, ""), "Reconstruction");
    G(o.AddFloat("View", "RenderScale", "VR resolution", &rs, 0, 2, 0.05f, 2, ""), "VR resolution");
    G(o.AddButtons("View", "Resolution", [] { return std::string("2448 x 2448 per eye"); }, {"HEADSET DEFAULT"}, {[]{}}, ""), "VR resolution");
    G(o.AddInt("View", "FpsLimit", "Frame limiter (fps)", &fps, 0, 240, 5, ""), "Performance");
    G(o.AddBool("View", "FoveatedDlss", "Foveated DLSS", &fd, ""), "Performance");
    G(o.AddBool("View", "FoveatedRendering", "Foveated rendering", &fr, ""), "Performance");
    G(o.AddAction("View", "Recenter view (F9)", []{}, ""), "Quick actions");
    G(o.AddAction("View", "First person on / off (End)", []{}, ""), "Quick actions");
    G(o.AddBool("Camera", "HeadAim", "Head aim", &ha, ""), "Aiming");
    auto& t = o.AddChoice("Camera", "HeadAimTrigger", "Head aim: HUD locks to the view", &trig, {"Crosshair","Key","Always"}, ""); t.choiceLabels = {"Bow crosshair shown","Q / LT (bow aim button)","Always"}; t.group = "Aiming";
    static bool dp = true; G(o.AddBool("Camera", "DecoupledPitch", "Decoupled pitch", &dp, ""), "Aiming");
    static bool hsf = true, hsc = true, hsp = false; static float hold = 5.f, rate = 0.35f; static std::string hdev = "Auto";
    G(o.AddBool("Camera", "HeadAimFirstPerson", "Head steering in first person", &hsf, ""), "Head steering");
    G(o.AddBool("Camera", "HeadAimCombat", "Head steering in combat", &hsc, ""), "Head steering");
    G(o.AddFloat("Camera", "HeadAimCombatHold", "Combat steering: hold (s)", &hold, 0.5f, 30, 0.5f, 1, ""), "Head steering");
    G(o.AddBool("Camera", "HeadAimCombatPitch", "Combat steering: also up / down", &hsp, ""), "Head steering");
    auto& hdv = o.AddChoice("Camera", "HeadAimDevice", "Steering input", &hdev, {"Auto","Pad","Mouse"}, ""); hdv.choiceLabels = {"Auto (last used)","Pad right stick","Mouse"}; hdv.group = "Head steering";
    G(o.AddBool("Camera", "FirstPerson", "First person (End)", &fp, "Your view in the character's head instead of behind the shoulder - every character (Kliff, Damian, Oongka), on foot, in combat, aiming, riding, gliding, swimming and climbing. The head position comes from the game's own camera: the first-person camera presets put the camera on the head bone at the closest zoom level; this switch zooms the game camera all the way in (and back out). Cutscenes keep their own cameras."), "First person");
    G(o.AddFloat("Camera", "FpOffsetX", "Eye X (right)", &fpx, -1, 1, 0.01f, 2, ""), "First person");
    G(o.AddFloat("Camera", "FpOffsetY", "Eye Y (up)", &fpy, -1, 1, 0.01f, 2, ""), "First person");
    G(o.AddFloat("Camera", "FpOffsetZ", "Eye Z (forward)", &fpz, -1, 1, 0.01f, 2, ""), "First person");
    G(o.AddFloat("Camera", "FpBobFilter", "Head bob filter", &bob, 0, 1, 0.05f, 2, ""), "First person");
    G(o.AddBool("Camera", "FpSuspendCutscenes", "Cutscenes keep their camera", &sus, ""), "First person");
    G(o.AddInt("Camera", "FpZoomNotches", "Zoom steps in", &zin, -30, 30, 1, ""), "First person");
    G(o.AddInt("Camera", "FpZoomOutNotches", "Zoom steps back out", &zout, 0, 30, 1, ""), "First person");
    G(o.AddAction("Camera", "Zoom in again", []{}, ""), "First person");
    G(o.AddFloat("Camera", "OffsetStepCm", "Offset step (cm per press)", &step, 1, 50, 1, 0, ""), "Third-person camera");
    G(o.AddFloat("Camera", "CameraOffsetX", "Camera X (right)", &cx, -5, 5, 0.05f, 2, ""), "Third-person camera");
    G(o.AddFloat("Camera", "CameraOffsetY", "Camera Y (up)", &cyy, -5, 5, 0.05f, 2, ""), "Third-person camera");
    G(o.AddFloat("Camera", "CameraOffsetZ", "Camera Z (forward)", &cz, -10, 10, 0.05f, 2, ""), "Third-person camera");
    G(o.AddAction("Camera", "Reset camera offsets", []{}, ""), "Third-person camera");
    G(o.AddBool("Camera", "RemoveLetterbox", "Cutscenes without black bars", &rl, ""), "Cutscenes");
    G(o.AddBool("HUD", "HudLayer", "HUD on its own panel", &hl, ""), "HUD panel");
    auto& h1 = o.AddChoice("HUD", "HudAnchor", "HUD anchor", &hudA, {"Head","World"}, ""); h1.choiceLabels = {"Follows head","Fixed in room"}; h1.group = "HUD panel";
    G(o.AddFloat("HUD", "HudDistance", "HUD distance (m)", &hd, 0.3f, 10, 0.1f, 1, ""), "HUD panel");
    auto& d1 = o.AddChoice("Graphics", "DlssPreset", "DLSS model", &dlss, {"Default","J","K","L","M"}, ""); d1.choiceLabels = {"Default","J (transformer)","K (transformer)","L (DLSS 4.5)","M (DLSS 4.5)"}; d1.group = "DLSS";
    G(o.AddFloat("Graphics", "LumaSharpen", "Sharpening", &sharp, 0, 3, 0.05f, 2, ""), "DLSS");
    auto& s1 = o.AddChoice("Screen", "ScreenshotView", "Screenshot (Delete)", &shotv, {"Left","Both"}, ""); s1.choiceLabels = {"Left eye","Both eyes side by side"}; s1.group = "Screenshots";
    G(o.AddAction("Advanced", "Debug: capture 4 frames (in 5 s)", []{}, ""), "Diagnostics");
    o.AddAction("Effects", "Undo all effect changes", []{}, "").group = "Game rendering features";
    const char* hkn[8] = {"hotkey_menu","hotkey_recenter","hotkey_recenter_2","hotkey_screenshot","hotkey_flat","hotkey_hud","hotkey_first_person","hotkey_vr_mode"};
    const char* hkl[8] = {"VR panel open / close","Recenter view","Recenter view (second binding)","Screenshot","Flat screen on / off","HUD panel on / off","First person on / off","Cycle VR mode"};
    for (int i = 0; i < 8; i++) { auto& op = o.AddHotkey("Hotkeys", hkn[i], hkl[i], &hk[i], ""); op.group = i < 7 ? "Mod" : "VR mode"; if (!i) op.noUnbind = true; }
    for (auto& op : o.All()) if (op.help.empty()) op.help = "Changes apply at once and are saved to cdvr_config.txt when the panel closes. Mouse: point, click, wheel.";
    menu::Settings s; s.texW = 1280; s.texH = 900; s.fontPx = 26.f; s.backgroundAlpha = 0.85f;
    s.statusLine = [] { return std::string("CDVR 1.2.1   RECON 3D   90 FPS   2448 x 2448 per eye   1st person   HEAD AIM crosshair"); };
    menu::core::InitImGui(s);
    unsigned char* tex; int tw, th; ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&tex, &tw, &th);
    menu::core::SetOpen(true);
    for (int k = 0; k < page; k++) input::g_inject = input::PageNext, menu::core::UpdateInput();
    int downs = page == 0 ? 0 : page == 1 ? 2 : 1; for (int k = 0; k < downs; k++) { input::g_inject = input::Down; menu::core::UpdateInput(); }
    input::g_mv = page == 1;
    for (int f = 0; f < 40; f++) { g_fakeTime += 0.05; menu::core::BuildFrame(); }
    Img im{1280, 900, std::vector<float>(1280 * 900 * 3)};
    for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++) {   // fake game scene behind: desert dusk
        float u = y / (float)im.h, v = x / (float)im.w; float* d = &im.c[(y * im.w + x) * 3];
        float dune = 0.55f + 0.05f * sinf(v * 9.f) + 0.03f * sinf(v * 23.f + 1.f);
        if (u < dune) { d[0] = 0.55f + 0.35f * u; d[1] = 0.35f + 0.25f * u; d[2] = 0.30f + 0.05f * u; }
        else { d[0] = 0.62f - 0.2f * (u - dune); d[1] = 0.42f - 0.15f * (u - dune); d[2] = 0.22f; }
    }
    Raster(im, ImGui::GetDrawData(), tex, tw, th);
    FILE* f = fopen(argc > 2 ? argv[2] : "out.ppm", "wb"); fprintf(f, "P6 %d %d 255\n", im.w, im.h);
    for (float c : im.c) { int v = (int)(powf(std::min(1.f, std::max(0.f, c)), 1.0f) * 255.f + 0.5f); fputc(v, f); }
    fclose(f);
}
