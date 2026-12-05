#pragma once
#include <cstdint>
#include <vector>
#include <initializer_list>
// Game camera hook (main view getter) - see camhook.cpp.
namespace camhook {
void CullFovDev(float deg);  // dev: cdvr_aim.trigger "cf<deg>" (-1 = config)
void Install();
std::vector<uintptr_t> FindPattern(const char* pattern);
// exact signature first, then looser fallbacks; the first one with exactly one match wins (what: name for the log / compat)
std::vector<uintptr_t> FindPatternAny(std::initializer_list<const char*> patterns, const char* what);
// CDVR 1.1: the drawn view of the main camera (reconstruction source): tangents left right up down, near plane
bool MainViewCamera(float tan[4], float* nearZ);
// CDVR 1.4 (Fast Stereo Reconstruction): the camera each eye was last drawn with, as the mod set it (world axes from the
// view matrix the game uses; the camera looks down -back). tan: left (negative), right, up, down (negative).
struct EyeCamera { float right[3], up[3], back[3], pos[3], tan[4], nearZ; bool valid; unsigned long long serial; };
bool LastEyeCamera(int eye, EyeCamera* out);
// head steering (aim.cpp) in HeadInCamera mode: the game's own camera yaw / pitch before the head pose
bool NodeGameCamera(float* yawDeg, float* pitchDeg);
uintptr_t FuncStart(uintptr_t addr);  // function containing addr (exception table), 0 if unknown  // exe code, read with ReadProcessMemory
long long FlashPresent();
int FlashStride();  // dev: save every Nth present after the flash  // dev: present count when the 180-deg flash camera was built (-1 none)
// The game's own main camera (before the head pose): yaw / pitch of its forward axis (deg), vertical FOV (deg).
bool GameCamera(float* yawDeg, float* pitchDeg, float* fovYDeg, uint64_t* serial);
// HeadInCamera: the head pose is in the game's camera node (aim / crosshair / culling follow the head).
bool HeadInCameraActive();
float GameFovY();  // the game camera's vertical FOV (deg) before the head pose, 0 if unknown
bool ScriptedCamera();      // the picture comes from a scripted camera, not the gameplay camera node (intro, cutscenes)
void CamSyncDev(int on);
void EyeNodeDev(int on);
void ScriptFixDev(int on);
void SourceHeadDev(int on);
void DetectLimits(float dist, float deg);  // dev: game-camera check limits  // dev: cutscene head at the source, -1 config, 0 off, 1 on   // dev: -1 config, 0 off, 1 on
void LogScriptFixSites();   // every 10 s while used  // dev: -1 config, 0 off, 1 on  // dev: -1 config, 0 off, 1 on
void NodeDev(int mode, float testYaw, float testPitch);  // dev: mode -1 config / 0 off / 1 on, fixed test turn
}
