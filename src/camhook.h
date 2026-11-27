#pragma once
#include <cstdint>
#include <vector>
// Game camera hook (main view getter) - see camhook.cpp.
namespace camhook {
void CullFovDev(float deg);  // dev: cdvr_aim.trigger "cf<deg>" (-1 = config)
void Install();
std::vector<uintptr_t> FindPattern(const char* pattern);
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
