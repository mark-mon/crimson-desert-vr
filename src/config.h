#pragma once
#include <string>
#include <vector>

namespace vr {

struct Config {
    bool enabled = true;

    // 0 = keep the game patches but don't hook rendering or start OpenXR
    // (use for RenderDoc / PIX captures of the plain game).
    bool vrOutput = true;

    // VRMode: 0 = Flat (game on a virtual screen, quad layer); 1 = Mono (head-tracked: the game camera follows the
    // headset and renders its field of view; both eyes see the same image on a projection layer); 2 = Native
    // (per-eye stereo rendering in gameplay). config.txt accepts the names or numbers. Default: Native.
    int vrMode = 2;   // CDVR: Native by default (user Nov 26 config)
    bool positionTracking = true;
    bool jitterSync = true;              // CDVR: both eyes of a tick get the same TAA / DLSS jitter, one phase per tick (jittersync)
    float jitterSyncSign[2] = {1, -1};   // pixel -> NDC signs of the projection offset (test 083; 0 = that axis not synced)
    int jitterSyncLag = 0;               // dev: token serial -> view serial offset
    float jitterTestNdc[2] = {0, 0};  // CDVR dev: right-eye projection offset (jitter research)
    float ipdScale = 1.0f;         // CDVR dev: eye separation scale (0 = both eyes at the head centre, for sync checks)
    float worldScale = 1.0f;       // game units per meter of head movement
    int poseLatencyFrames = 1;     // frames between the game's camera update and the Present that shows it
    float fovScale = 1.0f;         // >1 renders a wider field of view than the headset (reprojection margin)

    // Render resolution in Mono / Native (the game renders at its window's client size, so the mod sizes the window):
    // per-eye size = headset's recommended eye image (re-shaped to the rendered field of view) x renderScale.
    // renderWidth / renderHeight > 0 set the size directly. renderScale = 0: leave the window alone.
    float renderScale = 1.0f;
    int renderWidth = 0;
    int renderHeight = 0;

    // Native: DLSS keeps a separate history for each eye (right eye on its own Streamline viewport)
    bool perEyeDlss = true;
    // DLSS model preset forced on all quality modes: 0 = game / driver default, else sl::DLSSPreset (10 J, 11 K, 12 L, 13 M)
    int dlssPreset = 0;
    int dlssQuality = 0;
    bool perEyePrevCamera = true;
    int timeSync = 0;  // CDVR: 1 = the right-eye frame's main-thread clock replays the left frame's (stereo_render)
    // CDVR head aim (aim.cpp): while the bow is drawn the game camera follows the head (right-stick injection)
    bool headInCamera = true;  // CDVR: head pose in the game camera node ; aim follows the head
    bool headAim = true;
    bool holdTimerFields = true;  // CDVR: held (right-eye) frame: timer dt fields forced to 0, last counter restored (test 093)
    float heldFrameDt = 0.0f;  // CDVR: dt (s) the held frame gets (dev; test 095: dt 0 does not drop presses)
    bool scriptedOnScreen = false;  // CDVR: scenes from a scripted camera (intro tunnel, cutscenes) on the theater screen
    bool cameraSync = true;  // CDVR: the right-eye (held) frame gets the left frame's game camera (no camera motion between the eyes)
    bool eyeInNode = true;
    bool scriptedAtSource = false;  // CDVR: cutscene cameras - head + eye written into the camera object itself
    float cullingFov = -1.f;  // CDVR: FOV (deg) given to the game camera node (NPC culling); 0 = the game's own, -1 = headset + 10
    bool removeLetterbox = true;  // CDVR: skip the cinematic letterbox depth mask (bars show the scene; UI bars are kept off the HMD)
    bool scriptedEyeFix = true;  // CDVR: cutscene cameras - eye offset on every read of the camera position  // CDVR: per-eye offset also in the game camera node (terrain stereo)
    bool headInCameraKeep = false;  // CDVR dev: keep the head-turned camera in the game state; off: no benefit shown (tests 085-089)
    int headAimTrigger = 0;          // 0 = crosshair on the HUD, 1 = Q / LT, 2 = game FOV zoom, 3 = always (HUD always aim-locked)
    float headAimGain = 1500.f;      // stick units per degree of error
    float headAimGainI = 3000.f;     // stick units per degree-second (integral)
    float headAimStickMin = 8800.f;  // added over the game's stick dead zone (test 051: 7600 moved nothing, 8500 slowly)
    float headAimStickMax = 30000.f;
    float headAimDeadzoneDeg = 0.4f;
    float headAimSignX = 1.f, headAimSignY = 1.f;
    float headAimFovDrop = 0.04f;
    // CDVR 1.1 head steering: the game camera (so the character, the weapon swing, the bow and the movement direction)
    // is turned towards where the head looks - optional, in first person and / or in combat
    bool reconSceneDepth = true;      // CDVR 1.3.1: Recon without DLSS / FSR: copy the scene depth before the game clears it
    bool asymmetricEyes = true;       // CDVR 1.3.1: Native renders each eye's own off-centre frustum (the headset's size)
    bool fpBuiltIn = true;            // CDVR 1.3: the game's camera presets get first-person zoom level 0 in memory (no preset mod)
    int fpBone = 0;                   // 0 face (B_face_com, TrueFirstPerson), 1 head (Bip01 Head)
    bool fpHideHead = true;           // cut the head mesh in front of the camera (MeshCutOffset -0.06)
    bool decoupledPitch = true;       // CDVR 1.2.1: the game camera's pitch (mouse / right stick up-down) does not tilt the VR view;
                                      // the view's pitch is your head's (the game camera keeps its own for the game)
    bool headAimFirstPerson = false;  // first person: always (yaw and pitch)
    bool headAimCombat = false;       // combat: while fighting (an attack input in the last HeadAimCombatHold seconds), yaw only
    float headAimCombatHold = 5.f;    // seconds after the last attack input
    bool headAimCombatPitch = false;  // combat steering also follows the head's pitch
    int headAimDevice = 0;            // steering through 0 auto (the device used last), 1 pad right stick, 2 mouse
    float headAimMouseDegPerCount = 0.05f;  // starting estimate (learned while steering)
    float headAimSteerRate = 0.35f;   // fraction of the error corrected per frame (mouse steering)
    bool headAimPrecision = false;   // REMOVED (user Nov 26: interfered, no benefit) - always off, config key ignored  // CDVR: Streamline constants get this eye's own previous camera (native stereo)  // CDVR: 0 = the game's choice, else Streamline DLSSMode (1 Performance, 2 Balanced, 3 Quality, 4 Ultra Performance, 6 DLAA)
    float lumaSharpen = 0.f;
    float textureLodBias = 0.f;
    bool taaDebug = false;
    bool foveatedDlss = true;       // DLSS only on a centre rectangle of each eye (sharedtools foveated_dlss)
    float foveatedDlssSize = 0.5f;  // centre size, fraction of the eye image
    bool foveatedDlssTaa = true;    // periphery stabilised by the module's TAA (off: plain upscale of the render image)
    bool stereoNoiseSync = false;  // both eyes of a tick use the same noise pattern index (part of DlssGhostingFix)
    // shared upscaler history: no history at edges the other eye couldn't see (halo). 1 on; dev: 2 smear the mask,
    // 3 no history anywhere
    int stereoEdgeFix = 0;
    // per-eye upscaler history: the motion vectors DLSS gets are rebuilt (mvfix.cpp): 0 off, 1 camera motion only,
    // 2 + each eye's own object motion, 3 + the first pass's object motion for the second pass (default)
    int motionRebuild = 3;   // CDVR: per-eye motion vectors (tests 049-050): 0 off, 2 camera + object, 3 + right-eye object motion
    // dev (frame warp, warp.cpp): in Native stereo, 1 = the right eye shows its rebuild from the left eye (with the
    // real right camera), to check the rebuild against what the game draws
    int warpLab = 0;
    int devWarpOff = 0;   // dev bisect (alternate eye): 1 no capture at the upscaler, 2 no rebuild, 4 no motion rebuild / edge capture
    // dev (test PC, fixed headset): simulated head motion added to the tracked pose, so paths that only matter when
    // the head moves between frames get exercised. Amplitude in metres and degrees, period in seconds.
    float devHeadSwayM = 0, devHeadSwayDeg = 0, devHeadSwayPeriod = 4;
    bool disableDynamicResolution = true;   // DLSS: pin the render size (Streamline min = max = optimal): dynamic resolution
                                            // made the mod rebuild GPU objects constantly (0x139 bluescreens, 2026-11)
    bool devNoDlss = false;   // dev (test PC): report DLSS as unsupported to the game, so it falls back to FSR 3 (the
                              // game's config.xml does not switch the upscaler by itself, run 312)
    bool devCapture = false;  // dev: capture depth / motion vectors / camera per eye in plain Native (dumps with shots)
    bool cinematicTheater = true;  // in-engine cinematics on the theater screen (cinematic.cpp)
    // frame warp: around anything that moved, take the freshly drawn eye within this many depth-map texels (0 = off).
    // The rebuilt eye's own image keeps a faint old outline there otherwise (DLSS softens edges).
    int warpBand = 4;
    int warpBackSign = 1;    // dev: camera column 2 is back (+1) or forward (-1)
    bool warpMotion = false; // frame warp: move the other eye's held image by its own motion vectors (moving objects)
    bool warpObjects = true; // frame warp: things that move (object part of the drawn eye's rebuilt motion vectors) come from
                             // the drawn eye, not the rebuilt eye's tick-old own image (double characters, Nov 9)

    // Fixed foveated rendering (VRS Tier 2) in Mono / Native: full rate inside foveatedInner, 2x2 to foveatedMiddle,
    // foveatedOuterRate beyond (0 = 2x2, 1 = 4x4). Radii as a fraction of the image half height.
    bool foveatedRendering = true;  // CDVR: on by default (user Nov 26 config)
    float foveatedInner = 0.5f;
    float foveatedMiddle = 0.8f;
    int foveatedOuterRate = 0;  // CDVR: 2x2 (4x4 is visibly blocky for ~3 % in test 047)
    bool foveatedGaze = false;  // follow the eyes when the headset has eye tracking (XR_EXT_eye_gaze_interaction)

    // Virtual screen (meters, relative to the head pose at recenter time)
    float screenDistance = 2.5f;
    float screenWidth = 3.2f;
    float screenVerticalOffset = 0.0f;

    // HUD on its own layer (HudLayer = 1): head-locked panel in Mono / Native, on top of the screen in Flat / menus
    bool hudLayer = true;   // CDVR: UI swap chain binds -> HUD texture (ui_probe.cpp, test 038)
    float hudDistance = 1.5f;      // meters
    float hudWidth = 1.6f;         // meters
    float hudHeight = 0.0f;        // vertical offset, meters
    float hudAimDistance = 10.0f;  // CDVR: HUD distance while aiming (head-locked, centred): the crosshair near the target depth
    float hudAimSize = 1.0f;       // CDVR: HUD size while aiming, relative to its normal apparent size
    int hudAnchor = 1;             // 0 = follows the head, 1 = fixed in the room (placed at recenter); default World

    // In-headset settings menu (Insert, or hold L3 + R3): head-locked panel distance and width in meters
    float menuDistance = 1.0f;
    float menuWidth = 0.9f;
    float menuOffsetY = -0.05f;  // meters up (+) / down (-) from eye level
    int menuAnchor = 0;          // 0 = World (stays where it opened), 1 = Head (follows the headset)

    // Keyboard virtual-key code used to recenter the screen (legacy single key; the Hotkeys tab binds recenter now).
    // 0 = only the Hotkeys tab's bindings.
    int recenterKey = 0;

    // ---- CDVR 1.1: Camera tab
    // Third-person camera repositioning: metres along the game camera's own axes (right, up, forward), applied to the
    // camera node (render view, aim ray, culling) - live, gameplay camera only (cutscene cameras are left alone).
    float camOffsetX = 0.f, camOffsetY = 0.f, camOffsetZ = 0.f;
    float offsetStepCm = 5.f;       // panel step for the offset sliders (cm per press)
    // First person: the camera at the character's head. The head position comes from the game itself: the first-person
    // camera presets (bundled data pack, "Bip01 Head" pivot on zoom level 0) - the mod zooms the game camera all the
    // way in (End / panel) and back out, keeps it there, and filters / offsets the eye.
    bool firstPerson = false;
    float fpOffsetX = 0.f, fpOffsetY = 0.f, fpOffsetZ = 0.35f;  // 1.3.2: Z (FpEyeForward) 0.35 m forward by default  // eye fine-tune (m) in first person, camera axes
    float fpBobFilter = 0.5f;       // 0..1: smooths the head-bone bob of walk / run / combat animations (position only)
    int fpZoomNotches = 8;          // mouse-wheel notches sent to zoom fully in (the game's zoom levels)
    int fpZoomOutNotches = 3;       // notches back out when first person is switched off
    bool fpSuspendCutscenes = true; // scripted / cutscene cameras keep the game's camera (first person waits)

    // ---- CDVR 1.1: stereo reconstruction (VRMode = Recon): one view drawn, both eyes rebuilt from its depth
    float reconParallax = 1.0f;     // x the real eye distance
    float reconNearLimit = 0.35f;   // m: closer than this, depth grows more slowly (narrower gaps); 0 = off
    int reconGapReach = 96;         // pixels (at 1920 wide) a gap looks sideways for the background behind it
    float reconEyeCover = 0.5f;     // 1.3.2: share of each eye's outer strip the drawn view covers (GOTGVR recon_eye_cover; 0 fastest, 1 = wide view)
    float reconDetail = 0.5f;       // 1.3.2: blend band detail kept (0..1)
    float reconBlend = 2.0f;        // 1.3.2: blend band strength b (0..3; GOTGVR default 2): R = 6 max(1,b), s = min(0.3 b, 0.9)
    int reconEdgeGuard = 1;         // texels the fill keeps away from the background's edge (anti-aliased edge pixels carry the object)
    int reconDebug = 0;             // 1 = tint the rebuilt areas (orange stretched, red nothing found)

    // ---- CDVR 1.1: performance
    int fpsLimit = 0;               // frames per second cap at the game's Present (0 = off: the headset paces)

    // ---- CDVR 1.1: panel / screenshots / hotkeys
    float menuOpacity = 0.85f;      // panel background opacity
    int screenshotView = 0;         // 0 = left eye as the headset shows it, 1 = both eyes side by side
    std::vector<std::pair<std::string, std::string>> hotkeys;  // hotkey_<name> = <key> | <pad> (as written in the config)

    // Game patches (replace the equivalent (another mod) options)
    bool uncapCutsceneFps = true;
    bool disableDepthOfField = true;
    bool disableMotionBlur = true;
    int blurMenuFixHoldMs = 1000;    // live: how long the fix keeps the pause menu open (10..1000 ms)
    bool disableTaa = false;
    bool perEyeHistory = true;       // live: each eye's previous camera comes from its own last frame (motion vectors)         // live: replace the game's TAA pass with a plain copy (no effect with DLSS/FSR/XeSS)   // live: keep the game's motion blur off (also after loads)
    // Characters / animated objects: remove the other eye\'s offset from their motion vectors (taa.cpp, GPU pass).
    bool perEyeObjectMotion = true;
    // Both eyes of a tick use the same TAA / DLSS / FSR jitter sample (camera_hook.cpp).
    bool stereoJitterSync = true;
    // Per-eye DLSS: each eye\'s motion vectors against its own previous camera (cam_prev.cpp).
    bool perEyeMotionVectors = true;
    // Per-eye history for the game's temporal effects: TAA, fog, half-res effects (eye_history.cpp).
    bool perEyeEffectHistory = true;
    // Per-eye FSR 3 history: the right eye gets its own FidelityFX upscale context (ffx_hooks.cpp).
    bool perEyeFsr = true;
    // DlssGhostingFix: the one config / menu switch for the five per-eye fixes above (PerEyeDlss, PerEyeHistory,
    // PerEyeObjectMotion, StereoJitterSync, PerEyeMotionVectors); see ApplyDlssGhostingFix.
    bool dlssGhostingFix = false;  // CDVR: only per-eye DLSS viewports so far (PerEyeDlss); the rest not ported  // default on since the rebuilt motion vectors (Nov 9); off was sharper before (Oct 29)
    bool disableCinematicEffects = true;
    bool disableGraphicsDebuggerCheck = false;  // development only (RenderDoc / PIX); off for players

    // Load *.asi plugins (e.g. (another mod)) from the game folder, since this DLL
    // replaces the dinput8.dll that ASI loaders normally use.
    bool loadAsiPlugins = false;

    // Extra DLLs to load, separated by ';' (relative to the game folder)
    std::vector<std::wstring> chainLoad;

    bool verboseLog = false;

    // Development: load RenderDoc in-process for frame captures (see rdoc.h)
    bool renderDoc = false;
    // Pipeline-creation guard: always on under RenderDoc; PsoGuard = 1 also installs it (log only) without RenderDoc
    bool psoGuard = false;
    // Development: log frame flow (stacks, threads, per-second counts) for native stereo work
    bool frameProbe = false;
    // Let the game's NVAPI calls through RenderDoc (RenderDoc option AllowUnsupportedVendorExtensions = 0x10DE).
    // Without it the game doesn't recognise the NVIDIA GPU and picks wave-64 shaders the driver rejects.
    bool renderDocNvApi = true;
    int renderDocDelayMs = -1;  // <0: load at D3D12 device creation (Streamline bypassed); 0: at start; >0: after N ms
    std::wstring renderDocDir = L"";
    std::wstring captureDir = L"captures";
};

extern Config g_config;
void ApplyDlssGhostingFix();  // copy dlssGhostingFix to the five per-eye fields
void ApplyFoveatedDlss();     // pass FoveatedDlss / FoveatedDlssSize to the foveated DLSS module
extern std::wstring g_gameDir;

// Loads <gameDir>\config.txt, writing a commented default file if missing.
void LoadConfig();

}  // namespace vr
