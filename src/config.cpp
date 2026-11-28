#include "config.h"
#include "fovdlss.h"
#include "log.h"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <sstream>

namespace vr {

Config g_config;
std::wstring g_gameDir;

static const char* kDefaultConfig =
    "# CDVR configuration\n"
    "# Lines starting with # or ; are comments. Edit and restart the game to apply.\n"
    "\n"
    "# Master switch (1 = on, 0 = mod loads but does nothing)\n"
    "Enabled = 1\n"
    "\n"
    "# VR output (0 = game patches only, no OpenXR; use this for RenderDoc captures)\n"
    "VROutput = 1\n"
    "\n"
    "# Flat   = the game on a virtual screen in front of you\n"
    "# Mono   = head-tracked: the game camera follows the headset and fills your view (same image in both eyes)\n"
    "# Native = full stereo: in gameplay each eye is rendered from its own position (about twice the GPU cost)\n"
    "# Recon  = stereo reconstruction: ONE view drawn per frame, both eyes rebuilt from it and its depth (full frame\n"
    "#          rate - about twice the fps of Native; small fringes beside close objects)\n"
    "# F8 cycles the modes, F9 recenters (Hotkeys tab).\n"
    "VRMode = Native\n"
    "# Head position moves the camera too (1) or rotation only (0)\n"
    "PositionTracking = 1\n"
    "# Game units per meter of head movement\n"
    "WorldScale = 1.0\n"
    "# Frames between the game's camera update and the frame shown (raise if the image wobbles when turning)\n"
    "PoseLatencyFrames = 1\n"
    "# Render a slightly wider field of view than the headset (e.g. 1.1) to hide edges during reprojection\n"
    "FovScale = 1.0\n"
    "# Render resolution per eye in Mono / Native, relative to the headset's recommended size (1.0 = 100 %;\n"
    "# lower = faster, higher = sharper). The game window is resized to that (the desktop view is cropped).\n"
    "# 0 = leave the game's own resolution. RenderWidth / RenderHeight > 0 set the per-eye size directly.\n"
    "RenderScale = 1.0\n"
    "RenderWidth = 0\n"
    "RenderHeight = 0\n"
    "# Native: ghosting fix for DLSS and FSR 3 (per-eye upscaler history, per-eye camera history and motion vectors,\n"
    "# same jitter for both eyes, motion vectors rebuilt by the mod). Removes the halo around characters and the\n"
    "# one-eye noise when moving the head. 1 = on (default since 0.9.2; the old DlssGhostingFix key is ignored).\n"
    "DlssGhostingFixV2 = 1\n"
    "# Keep the render resolution fixed even if the game's dynamic resolution is on (DLSS). Resolution changes while\n"
    "# frames are in flight have been linked to driver crashes (bluescreens) in VR; also turn dynamic resolution off\n"
    "# in the game's graphics settings. 1 = on (default).\n"
    "DisableDynamicResolution = 1\n"
    "# DLSS model: Default (the game's / driver's choice), K (transformer, best quality), M (transformer, faster),\n"
    "# L (transformer, for Ultra Performance), J\n"
    "DlssPreset = Default\n"
    "# Stereo motion vector fix for DLSS in Native stereo: Full, Basic, Off\n"
    "MotionRebuild = Full\n"
    "# Head aim: while the bow is drawn the game aims where you look (1 = on)\n"
    "HeadAim = 1\n"
    "; the mouse / right stick pitch does not tilt the VR view (the head does)\n"
    "DecoupledPitch = 1\n"
    "; first person built in: the game's camera presets get a first-person zoom level in memory (restart to change)\n"
    "FpBuiltIn = 1\n"
    "FpBone = face\n"
    "FpHideHead = 1\n"
    "; Native: each eye rendered with the headset's own off-centre field of view (smaller, matches the headset)\n"
    "AsymmetricEyes = 1\n"
    "; Recon without DLSS / FSR: the scene depth is copied before the game clears it (0 = only DLSS / FSR depth)\n"
    "ReconSceneDepth = 1\n"
    "; head steering: the character / weapon / movement turn to where you look (optional)\n"
    "HeadAimFirstPerson = 0\n"
    "HeadAimCombat = 0\n"
    "HeadAimCombatHold = 5\n"
    "HeadAimCombatPitch = 0\n"
    "HeadAimDevice = auto\n"
    "# Sharpening (LumaSharpen) of the image in the headset: 0 = off, higher = sharper (never blurs); 0.65 is the\n"
    "# shader's original default, 1 to 1.5 suits DLSS Performance, max 5\n"
    "LumaSharpen = 0\n"
    "# Texture sharpness: extra mip LOD bias on the game's textures (negative = sharper, e.g. -0.5; too low shimmers)\n"
    "TextureLodBias = 0\n"
    "# Foveated DLSS: DLSS only on the centre of each eye (follows eye tracking with FoveatedGaze), the rest is the\n"
    "# game's image with a light TAA. Big performance gain with DLSS. Size = centre as a fraction of the eye image.\n"
    "FoveatedDlss = 1\n"
    "FoveatedDlssSize = 0.5\n"
    "# Foveated DLSS periphery: 1 = smoothed by a light TAA, 0 = plain upscale of the render image (cheaper)\n"
    "FoveatedDlssTaa = 1\n"
    "# Fixed foveated rendering (variable rate shading) in Mono / Native: full detail in the middle, coarser shading\n"
    "# towards the edges. Radii as a fraction of the half height; outer rate 2x2 or 4x4.\n"
    "FoveatedRendering = 1\n"
    "FoveatedInner = 0.5\n"
    "FoveatedMiddle = 0.8\n"
    "FoveatedOuterRate = 2x2\n"
    "# Move the full-detail centre with your eyes when the headset has eye tracking (otherwise fixed in the middle)\n"
    "FoveatedGaze = 0\n"
    "\n"
    "# Virtual screen placement, in meters, relative to your head when recentered\n"
    "ScreenDistance = 2.5\n"
    "ScreenWidth = 3.2\n"
    "ScreenVerticalOffset = 0.0\n"
    "\n"
    "# HUD on its own layer (1) or baked into the 3D image (0). In Mono / Native the HUD floats on a panel in front of\n"
    "# you (distance / width / height offset in meters); in Flat and in menus it is drawn on the screen as before.\n"
    "HudLayer = 1\n"
    "HudDistance = 1.5\n"
    "HudWidth = 1.6\n"
    "HudHeight = 0.0\n"
    "# While aiming a bow (head aim) the HUD is head-locked and centred on the aim; it moves out to HudAimDistance (m)\n"
    "# so the crosshair sits near the depth of what you aim at; HudAimSize scales it (1 = same apparent size as normal)\n"
    "HudAimDistance = 10.0\n"
    "HudAimSize = 1.0\n"
    "# HUD panel: Head = follows your view, World = stays in place in the room (placed in front of you at recenter)\n"
    "HudAnchor = World\n"
    "\n"
    "# In-headset settings menu: Insert key, or hold L3 + R3 (both stick clicks). Distance and width in meters.\n"
    "MenuDistance = 1.0\n"
    "MenuWidth = 0.9\n"
    "# Menu height offset (m) and anchor: World = stays where it opened (turn your head to read it), Head = follows\n"
    "MenuOffsetY = -0.05\n"
    "MenuAnchor = World\n"
    "\n"
    "# ---- Camera (VR panel: Camera tab) ----\n"
    "# Third-person camera position, metres along the game camera's axes (right, up, forward)\n"
    "CameraOffsetX = 0.00\n"
    "CameraOffsetY = 0.00\n"
    "CameraOffsetZ = 0.00\n"
    "# First person (End): the camera at the character's head (needs the bundled first-person camera presets)\n"
    "FirstPerson = 0\n"
    "FpOffsetX = 0.00\n"
    "FpOffsetY = 0.00\n"
    "FpEyeForward = 0.35\n"
    "FpBobFilter = 0.50\n"
    "FpZoomNotches = 8\n"
    "FpZoomOutNotches = 3\n"
    "FpSuspendCutscenes = 1\n"
    "\n"
    "# ---- Stereo reconstruction: removed in 1.3.5 (unused) ----\n"
    "ReconParallax = 1.00\n"
    "ReconNearLimit = 0.35\n"
    "ReconGapReach = 96\n"
    "ReconEyeCover = 0.50\n"
    "ReconBlend = 2.00\n"
    "ReconDetail = 0.50\n"
    "ReconEdgeGuard = 1\n"
    "ReconDebug = 0\n"
    "\n"
    "# ---- Performance ----\n"
    "# Frame limiter at the game's Present (fps, 0 = off: the headset paces the game)\n"
    "FpsLimit = 0\n"
    "\n"
    "# ---- Panel and screenshots ----\n"
    "MenuOpacity = 0.85\n"
    "# Screenshot (Delete): 0 = left eye, 1 = both eyes side by side (PNG in the CDVR\\screenshots folder)\n"
    "ScreenshotView = 0\n"
    "\n"
    "# ---- Hotkeys (VR panel: Hotkeys tab) - <key> | <pad buttons>; \"none\" = unbound ----\n"
    "hotkey_menu = INSERT | L3+R3\n"
    "hotkey_recenter = F9 | none\n"
    "hotkey_screenshot = DELETE | none\n"
    "hotkey_flat = F6 | none\n"
    "hotkey_hud = F7 | none\n"
    "hotkey_first_person = END | none\n"
    "hotkey_vr_mode = F8 | none\n"
    "\n"
    "# ---- Game patches (1 = on, 0 = off) ----\n"
    "# Remove the 30 fps cap in real-time cutscenes and photo mode\n"
    "UncapCutsceneFPS = 1\n"
    "# Turn off depth of field everywhere (blur is uncomfortable in VR)\n"
    "DisableDepthOfField = 1\n"
    "# Keep motion blur off: after loads the game turns its motion blur back on (the eye offset then smears the VR image);\n"
    "# the mod keeps the game's blur strength at its Off value\n"
    "DisableMotionBlur = 1\n"
    "# Turn the game's TAA off (anti-aliasing setting TAA only; DLSS / FSR / XeSS are not affected). Sharper, but aliased\n"
    "DisableTAA = 0\n"
    "# Turn off cutscene / photo mode vignette, film grain and chromatic aberration\n"
    "DisableCinematicEffects = 1\n"
    "# Fill the black cinematic bars with the scene (cutscenes become full-view VR)\n"
    "RemoveLetterbox = 1\n"
    "\n"
    "# Load *.asi plugins from the game folder. Not needed any more for the patches above;\n"
    "# if you turn this on together with (another mod), disable the same features in one of them.\n"
    "LoadAsiPlugins = 0\n"
    "\n"
    "# Extra DLLs to load, separated by ';' (relative to the game folder)\n"
    "ChainLoad =\n"
    "\n"
    "# Extra logging to cdvr.log\n"
    "VerboseLog = 0\n"
    "\n"
    "# ---- Development ----\n"
    "# Load RenderDoc into the game for frame captures (use with VROutput = 0)\n"
    "RenderDoc = 0\n"
    "# When to load RenderDoc: -1 = when the game creates its D3D12 device (bypasses Streamline/DLSS; recommended),\n"
    "# 0 = at start (the game quits), N = after N ms\n"
    "RenderDocDelayMs = -1\n"
    "# Let the game's NVAPI calls through RenderDoc (without it the game picks AMD wave-64 shaders and quits)\n"
    "RenderDocNvAPI = 1\n"
    "# Guard pipeline creation (always on under RenderDoc; 1 = also log pipeline failures without RenderDoc)\n"
    "PsoGuard = 0\n";

static std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

static bool ParseBool(const std::string& v) {
    std::string l = Lower(v);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}

static std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

void ApplyDlssGhostingFix() {
    const bool on = g_config.dlssGhostingFix;
    // CDVR: PerEyeDlss (one DLSS viewport per eye) is independent of the (not yet ported) rest of the ghosting fix
    g_config.perEyeHistory = g_config.perEyeObjectMotion = g_config.stereoJitterSync =
        g_config.perEyeMotionVectors = g_config.perEyeEffectHistory = g_config.perEyeFsr = g_config.stereoNoiseSync = on;
}

void ApplyFoveatedDlss() {
    fovdlss::Config c;
    c.enabled = g_config.foveatedDlss;
    c.width = c.height = g_config.foveatedDlssSize;
    c.periphDlss = false;  // a 2nd DLSS pass for the periphery costs as much as it saves (DLSS 310)
    c.periphTaa = g_config.foveatedDlssTaa;
    fovdlss::SetConfig(c);
}

void LoadConfig() {
    std::wstring path = g_gameDir + L"\\cdvr_config.txt";
    std::ifstream in{std::filesystem::path(path)};
    if (!in) {
        LOG("config.txt not found, writing defaults");
        std::ofstream out{std::filesystem::path(path)};
        if (out) out << kDefaultConfig;
        ApplyDlssGhostingFix();  // the five per-eye fixes follow DlssGhostingFix (default off)
        return;
    }

    std::string line;
    int lineNo = 0;
    int devEffectHistory = -1, devFsr = -1, devNoise = -1, devObjMotion = -1;
    while (std::getline(in, line)) {
        ++lineNo;
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            LOG("config.txt:%d: ignored (no '=')", lineNo);
            continue;
        }
        std::string key = Lower(Trim(line.substr(0, eq)));
        std::string val = Trim(line.substr(eq + 1));

        Config& c = g_config;
        if (key == "enabled") c.enabled = ParseBool(val);
        else if (key == "vroutput") c.vrOutput = ParseBool(val);
        else if (key == "screendistance") c.screenDistance = std::clamp((float)atof(val.c_str()), 0.3f, 50.0f);
        else if (key == "screenwidth") c.screenWidth = std::clamp((float)atof(val.c_str()), 0.2f, 100.0f);
        else if (key == "screenverticaloffset") c.screenVerticalOffset = (float)atof(val.c_str());
        else if (key == "recenterkey") {   // recenter is on the Hotkeys tab (hotkey_recenter); an old custom RecenterKey
            const int k = (int)strtol(val.c_str(), nullptr, 0);   // still works next to it. 0x77 (F8, the 1.0 default) is
            c.recenterKey = k == 0x77 ? 0 : k;                      // ignored: F8 cycles the VR mode now.
        }
        else if (key.rfind("hotkey_", 0) == 0) c.hotkeys.emplace_back(key, val);
        else if (key == "cameraoffsetx") c.camOffsetX = std::clamp((float)atof(val.c_str()), -10.f, 10.f);
        else if (key == "cameraoffsety") c.camOffsetY = std::clamp((float)atof(val.c_str()), -10.f, 10.f);
        else if (key == "cameraoffsetz") c.camOffsetZ = std::clamp((float)atof(val.c_str()), -20.f, 20.f);
        else if (key == "offsetstepcm") c.offsetStepCm = std::clamp((float)atof(val.c_str()), 1.f, 50.f);
        else if (key == "firstperson") c.firstPerson = false;   // 1.3.5: never on at start (only the hotkey / VR panel turn it on)
        else if (key == "fpoffsetx") c.fpOffsetX = std::clamp((float)atof(val.c_str()), -1.f, 1.f);
        else if (key == "fpoffsety") c.fpOffsetY = std::clamp((float)atof(val.c_str()), -1.f, 1.f);
        else if (key == "fpeyeforward") c.fpOffsetZ = std::clamp((float)atof(val.c_str()), -1.f, 1.f);
        else if (key == "fpbobfilter") c.fpBobFilter = std::clamp((float)atof(val.c_str()), 0.f, 1.f);
        else if (key == "fpzoomnotches") c.fpZoomNotches = std::clamp(atoi(val.c_str()), 1, 30);
        else if (key == "fpzoomoutnotches") c.fpZoomOutNotches = std::clamp(atoi(val.c_str()), 0, 30);
        else if (key == "fpsuspendcutscenes") c.fpSuspendCutscenes = ParseBool(val);
        else if (key == "reconparallax") c.reconParallax = std::clamp((float)atof(val.c_str()), 0.f, 2.f);
        else if (key == "reconnearlimit") c.reconNearLimit = std::clamp((float)atof(val.c_str()), 0.f, 2.f);
        else if (key == "recongapreach") c.reconGapReach = std::clamp(atoi(val.c_str()), 8, 256);
        else if (key == "reconeyecover") c.reconEyeCover = std::clamp((float)atof(val.c_str()), 0.f, 1.f);
        else if (key == "recondetail") c.reconDetail = std::clamp((float)atof(val.c_str()), 0.f, 1.f);
        else if (key == "reconblend") c.reconBlend = std::clamp((float)atof(val.c_str()), 0.f, 3.f);
        else if (key == "reconedgeguard") c.reconEdgeGuard = std::clamp(atoi(val.c_str()), 0, 4);
        else if (key == "recondebug") c.reconDebug = std::clamp(atoi(val.c_str()), 0, 2);
        else if (key == "fpslimit") c.fpsLimit = std::clamp(atoi(val.c_str()), 0, 360);
        else if (key == "menuopacity") c.menuOpacity = std::clamp((float)atof(val.c_str()), 0.3f, 1.f);
        else if (key == "screenshotview") c.screenshotView = std::clamp(atoi(val.c_str()), 0, 1);
        else if (key == "loadasiplugins") c.loadAsiPlugins = ParseBool(val);
        else if (key == "uncapcutscenefps") c.uncapCutsceneFps = ParseBool(val);
        else if (key == "disabledepthoffield") c.disableDepthOfField = ParseBool(val);
        else if (key == "disablemotionblur" || key == "blurrendermenufix") c.disableMotionBlur = ParseBool(val);
        else if (key == "blurmenufixholdms") c.blurMenuFixHoldMs = std::clamp(atoi(val.c_str()) / 10 * 10, 10, 1000);
        else if (key == "disabletaa") c.disableTaa = ParseBool(val);
        else if (key == "taadebug") c.taaDebug = ParseBool(val);
        else if (key == "foveateddlss") c.foveatedDlss = ParseBool(val);
        else if (key == "foveateddlsstaa") c.foveatedDlssTaa = ParseBool(val);
        else if (key == "foveateddlsssize") c.foveatedDlssSize = std::clamp((float)atof(val.c_str()), 0.2f, 1.0f);
        else if (key == "stereoedgefix") {
            std::string l = val;
            for (auto& ch : l) ch = (char)tolower((unsigned char)ch);
            c.stereoEdgeFix = l == "on" ? 1 : l == "test" ? 4 : l == "test2" ? 3 : l == "off" ? 0 : atoi(val.c_str());
        }
        else if (key == "warplab") c.warpLab = atoi(val.c_str());
        else if (key == "motionrebuild") {
            const std::string l = Lower(val);
            c.motionRebuild = l == "wind" ? 4 : (l == "on" || l == "full") ? 3 : l == "basic" ? 2 : l == "off" ? 0 : std::clamp(atoi(val.c_str()), 0, 4);
        }
        else if (key == "devcapture") c.devCapture = ParseBool(val);
        else if (key == "devnodlss") c.devNoDlss = ParseBool(val);
        else if (key == "disabledynamicresolution") c.disableDynamicResolution = ParseBool(val);
        else if (key == "devheadsway") sscanf_s(val.c_str(), "%f,%f,%f", &c.devHeadSwayM, &c.devHeadSwayDeg, &c.devHeadSwayPeriod);
        else if (key == "cinematictheater") c.cinematicTheater = ParseBool(val);
        else if (key == "warpobjects") c.warpObjects = ParseBool(val);
        else if (key == "warpedgeband") c.warpBand = std::clamp(atoi(val.c_str()), 0, 16);
        else if (key == "warpbacksign") c.warpBackSign = atoi(val.c_str()) < 0 ? -1 : 1;
        else if (key == "warpmotion") c.warpMotion = ParseBool(val);
        else if (key == "dlssghostingfixv2") c.dlssGhostingFix = ParseBool(val);
        else if (key == "dlssghostingfix") LOG("config.txt:%d: DlssGhostingFix (0.9.0) is ignored; the fix is on by default, DlssGhostingFixV2 = 0 turns it off", lineNo);
        else if (key == "timesync") c.timeSync = atoi(val.c_str());
        else if (key == "pereyeprevcamera") c.perEyePrevCamera = ParseBool(val);
        else if (key == "headaim") c.headAim = ParseBool(val);
        else if (key == "headincamera") c.headInCamera = ParseBool(val);
        else if (key == "holdtimerfields") c.holdTimerFields = ParseBool(val);
        else if (key == "heldframedt") c.heldFrameDt = std::clamp((float)atof(val.c_str()), 0.0f, 0.01f);
        else if (key == "scriptedonscreen") c.scriptedOnScreen = ParseBool(val);
        else if (key == "camerasync") c.cameraSync = ParseBool(val);
        else if (key == "scriptedeyefix") c.scriptedEyeFix = ParseBool(val);
        else if (key == "npcculling") { std::string m = Lower(val); c.cullingFov = m == "game" ? 0.f : -1.f; }
        else if (key == "cullingfov") c.cullingFov = std::clamp((float)atof(val.c_str()), -1.f, 150.f);
        else if (key == "removeletterbox") c.removeLetterbox = ParseBool(val);
        else if (key == "cutsceneheadatsource") c.scriptedAtSource = ParseBool(val);
        else if (key == "eyeinnode") c.eyeInNode = ParseBool(val);
        else if (key == "headincamerakeep") c.headInCameraKeep = ParseBool(val);
        else if (key == "headaimtrigger") { std::string m = Lower(val); c.headAimTrigger = (m == "key" || m == "1") ? 1 : (m == "zoom" || m == "fov" || m == "2") ? 2 : (m == "always" || m == "3") ? 3 : 0; }
        else if (key == "headaimgaini") c.headAimGainI = (float)atof(val.c_str());
        else if (key == "headaimgain") c.headAimGain = (float)atof(val.c_str());
        else if (key == "headaimstickmin") c.headAimStickMin = (float)atof(val.c_str());
        else if (key == "headaimstickmax") c.headAimStickMax = (float)atof(val.c_str());
        else if (key == "headaimdeadzone") c.headAimDeadzoneDeg = (float)atof(val.c_str());
        else if (key == "headaimsignx") c.headAimSignX = atof(val.c_str()) < 0 ? -1.f : 1.f;
        else if (key == "headaimsigny") c.headAimSignY = atof(val.c_str()) < 0 ? -1.f : 1.f;
        else if (key == "headaimprecision") {}  // removed (user Nov 26): the precision aim helper is gone, old lines ignored
        else if (key == "reconscenedepth") c.reconSceneDepth = ParseBool(val);
        else if (key == "asymmetriceyes") c.asymmetricEyes = ParseBool(val);
        else if (key == "fpbuiltin") c.fpBuiltIn = ParseBool(val);
        else if (key == "fpbone") { std::string m = Lower(val); c.fpBone = (m == "head" || m == "1") ? 1 : 0; }
        else if (key == "fphidehead") c.fpHideHead = ParseBool(val);
        else if (key == "decoupledpitch") c.decoupledPitch = ParseBool(val);
        else if (key == "headaimfirstperson") c.headAimFirstPerson = ParseBool(val);
        else if (key == "headaimcombat") c.headAimCombat = ParseBool(val);
        else if (key == "headaimcombathold") c.headAimCombatHold = std::clamp((float)atof(val.c_str()), 0.5f, 30.f);
        else if (key == "headaimcombatpitch") c.headAimCombatPitch = ParseBool(val);
        else if (key == "headaimdevice") { std::string m = Lower(val); c.headAimDevice = (m == "pad" || m == "1") ? 1 : (m == "mouse" || m == "2") ? 2 : 0; }
        else if (key == "headaimmousedegpercount") c.headAimMouseDegPerCount = std::clamp((float)atof(val.c_str()), 0.001f, 1.f);
        else if (key == "headaimsteerrate") c.headAimSteerRate = std::clamp((float)atof(val.c_str()), 0.05f, 0.9f);
        else if (key == "headaimfovdrop") c.headAimFovDrop = (float)atof(val.c_str());
        else if (key == "dlssquality") {}  // user Nov 25: removed (the game's DLSS setting is used); old files ignored
        else if (key == "dlsspreset") {
            const std::string l = Lower(val);
            c.dlssPreset = l == "j" ? 10 : l == "k" ? 11 : l == "l" ? 12 : l == "m" ? 13 : 0;
        }
        // the five parts of DlssGhostingFix (older config files): accepted, set from DlssGhostingFix
        else if (key == "pereyeeffecthistory") devEffectHistory = ParseBool(val);  // dev: overrides DlssGhostingFix
        else if (key == "pereyefsr") devFsr = ParseBool(val);
        else if (key == "stereonoisesync") devNoise = ParseBool(val);  // dev: overrides DlssGhostingFix                      // dev: overrides DlssGhostingFix
        else if (key == "pereyeobjectmotion") devObjMotion = ParseBool(val);  // dev: overrides DlssGhostingFix
        else if (key == "pereyehistory" || key == "stereojittersync" || key == "pereyemotionvectors" || key == "pereyedlss") {}
        else if (key == "disablecinematiceffects") c.disableCinematicEffects = ParseBool(val);
        else if (key == "disablegraphicsdebuggercheck") c.disableGraphicsDebuggerCheck = ParseBool(val);
        else if (key == "verboselog") c.verboseLog = ParseBool(val);
        else if (key == "renderdoc") c.renderDoc = ParseBool(val);
        else if (key == "renderdocdir") c.renderDocDir = Widen(val);
        else if (key == "renderdocnvapi") c.renderDocNvApi = ParseBool(val);
        else if (key == "psoguard") c.psoGuard = ParseBool(val);
        else if (key == "frameprobe") c.frameProbe = ParseBool(val);
        else if (key == "vrmode") {
            std::string m = Lower(val);
            if (m == "flat" || m == "0") c.vrMode = 0;
            else if (m == "mono" || m == "1") c.vrMode = 1;
            else if (m == "native" || m == "2") c.vrMode = 2;
            else if (m == "recon" || m == "reconstruction" || m == "4") { c.vrMode = 2; LOG("config.txt:%d: VRMode Recon was removed; using Native", lineNo); }
            else if (m == "devalteye") c.vrMode = 3;  // dev only: alternate eye crashes the game when switched to (user Nov 26)
            else if (m == "devwarp" || m == "alteye" || m == "aer") { c.vrMode = 2; LOG("config.txt:%d: VRMode AltEye was removed (crashed the game); using Native", lineNo); }  // CDVR: alternate eye per frame  // frame warp: development only (ghosts moving characters, Nov 10)
            else if (m == "warp" || m == "3") { c.vrMode = 2; LOG("config.txt:%d: VRMode Warp is not available in this release; using Native", lineNo); }
            else LOG("config.txt:%d: VRMode '%s' unknown (Flat, Mono, Native); using Flat", lineNo, val.c_str());
        }
        else if (key == "positiontracking") c.positionTracking = ParseBool(val);
        else if (key == "jittersync") {}  // user Nov 26: removed from the menu, always on (a saved 0 would turn it off unseen)
        else if (key == "devjittersync") c.jitterSync = atoi(val.c_str()) != 0;
        else if (key == "jittersyncsignx") c.jitterSyncSign[0] = (float)atof(val.c_str());
        else if (key == "jittersyncsigny") c.jitterSyncSign[1] = (float)atof(val.c_str());
        else if (key == "jittertestx") c.jitterTestNdc[0] = (float)atof(val.c_str());
        else if (key == "jittertesty") c.jitterTestNdc[1] = (float)atof(val.c_str());
        else if (key == "ipdscale") c.ipdScale = std::clamp((float)atof(val.c_str()), 0.0f, 4.0f);
        else if (key == "worldscale") c.worldScale = std::clamp((float)atof(val.c_str()), 0.01f, 100.0f);
        else if (key == "poselatencyframes") c.poseLatencyFrames = std::clamp(atoi(val.c_str()), 0, 4);
        else if (key == "fovscale") c.fovScale = std::clamp((float)atof(val.c_str()), 0.5f, 1.5f);
        else if (key == "texturelodbias") c.textureLodBias = std::clamp((float)atof(val.c_str()), -3.0f, 1.0f);
        else if (key == "lumasharpen") c.lumaSharpen = std::clamp((float)atof(val.c_str()), 0.0f, 5.0f);
        else if (key == "renderscale") c.renderScale = std::clamp((float)atof(val.c_str()), 0.0f, 3.0f);
        else if (key == "renderwidth") c.renderWidth = std::clamp(atoi(val.c_str()), 0, 8192);
        else if (key == "foveatedrendering") c.foveatedRendering = ParseBool(val);
        else if (key == "foveatedgaze") c.foveatedGaze = ParseBool(val);
        else if (key == "foveatedinner") c.foveatedInner = std::clamp((float)atof(val.c_str()), 0.05f, 2.0f);
        else if (key == "foveatedmiddle") c.foveatedMiddle = std::clamp((float)atof(val.c_str()), 0.05f, 3.0f);
        else if (key == "foveatedouterrate") { std::string m = Lower(val); c.foveatedOuterRate = (m == "4x4" || m == "1") ? 1 : 0; }
        else if (key == "renderheight") c.renderHeight = std::clamp(atoi(val.c_str()), 0, 8192);
        else if (key == "hudlayer") c.hudLayer = ParseBool(val);
        else if (key == "huddistance") c.hudDistance = std::clamp((float)atof(val.c_str()), 0.3f, 10.0f);
        else if (key == "hudwidth") c.hudWidth = std::clamp((float)atof(val.c_str()), 0.2f, 10.0f);
        else if (key == "hudaimdistance") c.hudAimDistance = std::clamp((float)atof(val.c_str()), 0.3f, 100.0f);
        else if (key == "hudaimsize") c.hudAimSize = std::clamp((float)atof(val.c_str()), 0.2f, 5.0f);
        else if (key == "hudheight") c.hudHeight = std::clamp((float)atof(val.c_str()), -3.0f, 3.0f);
        else if (key == "hudanchor") c.hudAnchor = (val == "World" || val == "world" || val == "1") ? 1 : 0;
        else if (key == "menudistance") c.menuDistance = std::clamp((float)atof(val.c_str()), 0.3f, 5.0f);
        else if (key == "menuwidth") c.menuWidth = std::clamp((float)atof(val.c_str()), 0.2f, 5.0f);
        else if (key == "menuoffsety") c.menuOffsetY = std::clamp((float)atof(val.c_str()), -1.0f, 1.0f);
        else if (key == "menuanchor") { std::string m = Lower(val); c.menuAnchor = (m == "head" || m == "1") ? 1 : 0; }
        else if (key == "renderdocdelayms") c.renderDocDelayMs = atoi(val.c_str());
        else if (key == "capturedir") c.captureDir = Widen(val);
        else if (key == "chainload") {
            std::stringstream ss(val);
            std::string item;
            while (std::getline(ss, item, ';')) {
                item = Trim(item);
                if (!item.empty()) c.chainLoad.push_back(Widen(item));
            }
        } else {
            LOG("config.txt:%d: unknown key '%s'", lineNo, key.c_str());
        }
    }

    ApplyDlssGhostingFix();
    if (devEffectHistory >= 0) g_config.perEyeEffectHistory = devEffectHistory != 0;
    if (devFsr >= 0) g_config.perEyeFsr = devFsr != 0;
    if (devNoise >= 0) g_config.stereoNoiseSync = devNoise != 0;
    if (devObjMotion >= 0) g_config.perEyeObjectMotion = devObjMotion != 0;
    LOG("Config: DlssGhostingFix=%d (per-eye effect history %d, per-eye FSR %d)", g_config.dlssGhostingFix,
        g_config.perEyeEffectHistory, g_config.perEyeFsr);
    LOG("Config: Enabled=%d ScreenDistance=%.2f ScreenWidth=%.2f ScreenVerticalOffset=%.2f RecenterKey=0x%X "
        "LoadAsiPlugins=%d ChainLoad=%zu VerboseLog=%d",
        g_config.enabled, g_config.screenDistance, g_config.screenWidth, g_config.screenVerticalOffset,
        g_config.recenterKey, g_config.loadAsiPlugins, g_config.chainLoad.size(), g_config.verboseLog);
    static const char* kModes[] = {"Flat", "Mono", "Native", "AltEye", "Recon"};
    LOG("Config: VROutput=%d VRMode=%s PositionTracking=%d WorldScale=%.2f PoseLatencyFrames=%d FovScale=%.2f",
        g_config.vrOutput, kModes[g_config.vrMode], g_config.positionTracking, g_config.worldScale, g_config.poseLatencyFrames,
        g_config.fovScale);
    LOG("Config: LumaSharpen=%.2f TextureLodBias=%.2f FoveatedDlss=%d FoveatedDlssSize=%.2f", g_config.lumaSharpen,
        g_config.textureLodBias, g_config.foveatedDlss, g_config.foveatedDlssSize);
    LOG("Config: RenderScale=%.2f RenderWidth=%d RenderHeight=%d PerEyeDlss=%d", g_config.renderScale, g_config.renderWidth,
        g_config.renderHeight, g_config.perEyeDlss);
    LOG("Config: FoveatedRendering=%d FoveatedInner=%.2f FoveatedMiddle=%.2f FoveatedOuterRate=%s FoveatedGaze=%d",
        g_config.foveatedRendering, g_config.foveatedInner, g_config.foveatedMiddle, g_config.foveatedOuterRate ? "4x4" : "2x2",
        g_config.foveatedGaze);
    LOG("Config: DisableMotionBlur=%d BlurMenuFixHoldMs=%d DisableTAA=%d PerEyeHistory=%d PerEyeObjectMotion=%d StereoJitterSync=%d PerEyeMotionVectors=%d", g_config.disableMotionBlur,
        g_config.blurMenuFixHoldMs, g_config.disableTaa, g_config.perEyeHistory, g_config.perEyeObjectMotion, g_config.stereoJitterSync,
        g_config.perEyeMotionVectors);
    LOG("Config: UncapCutsceneFPS=%d DisableDepthOfField=%d DisableCinematicEffects=%d DisableGraphicsDebuggerCheck=%d",
        g_config.uncapCutsceneFps, g_config.disableDepthOfField, g_config.disableCinematicEffects,
        g_config.disableGraphicsDebuggerCheck);
}

}  // namespace vr
