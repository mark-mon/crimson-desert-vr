#pragma once
#include <d3d12.h>
// CDVR 1.2.1: the scene depth for stereo reconstruction without an upscaler (DLSS / FSR off).
// The game's main depth buffer (a depth-stencil view the size of the render target) is copied right before the game
// clears it for the next frame - the only moment its state is known (DEPTH_WRITE) - with a plain CopyResource, so the
// game's pipeline state is never touched. The copy is the previous frame's depth (one frame behind the picture).
namespace depthgrab {
void Install();      // before the D3D12 device is created (device / command-list vtable hooks through taa.cpp)
void SetTarget(unsigned w, unsigned h);  // the render size (swap chain): the depth buffer to take has this size
// The latest copy (state COPY_DEST; the reader transitions it): resource, SRV format, size. false: none / stale.
bool Latest(ID3D12Resource** res, DXGI_FORMAT* srvFmt, unsigned* w, unsigned* h, unsigned maxAgeMs = 250);
const char* Status();
}  // namespace depthgrab
