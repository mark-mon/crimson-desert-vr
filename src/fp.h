#pragma once
#include <cstdint>
// CDVR 1.1: first person (head-bone camera from the first-person camera presets) and the camera offsets. See fp.cpp.
namespace fp {
bool Enabled();                 // the player switched first person on
bool Active();                  // on, and the gameplay camera is shown (not a cutscene / scripted camera)
void Set(bool on, const char* why);
void Toggle();                  // End / panel
void Reassert();                // zoom fully in again (panel button: the game reset the zoom)
void Frame();                   // present thread, every frame
// CameraApply (game thread): the world-axis adjustment for the gameplay camera node (offsets + bob filter)
void NodeAdjust(const float pos[3], const float q[4], const int16_t sec[2], int pass, float out[3]);
const char* Status();
}  // namespace fp
