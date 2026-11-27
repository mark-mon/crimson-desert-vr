#pragma once
// Dev (CDVR): D3D12 frame structure probe - which render targets / UAVs / copies each command list touches, in which
// order lists are submitted, and where the swap chain buffers are written (UI pass hunt). cdvr_uiprobe.trigger.
#include <d3d12.h>
#include <dxgi1_4.h>
namespace ui_probe {
void OnDevice(ID3D12Device* dev, ID3D12CommandQueue* queue);
void OnPresent(IDXGISwapChain* sc);
void OwnWork(bool on);
bool InOwnWork();  // this thread is recording the mod's own Present work
// Present hook: our own work starts / ends on this thread (no HUD redirect)
}
